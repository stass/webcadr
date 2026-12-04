/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The Chaosnet interface (docs/device-contract.md section 9;
 * lm/cadr_chaos.h). The registers decode by their Unibus byte address; the
 * host's packets reach the interface through lm_cadr_chaos_offer().
 *
 * Who changes the CHAO fields:
 *
 * - csr: the guest's CSR write (9.3); bit 7 also a write of 764142, which
 *   clears it, and a transmission, which sets it; bit 15 also a reception,
 *   which sets it, and a read of 764144 past the end, which clears it;
 * - transmit_pointer, transmit_buffer: writes of 764142, a transmission,
 *   the CSR write;
 * - receive_size, receive_pointer, receive_buffer, flags: a reception, a
 *   read of 764144, the CSR write;
 * - every field but host_address: power-on. The bus reset changes nothing.
 *
 * Invariants every operation keeps, which the state-image reader checks
 * (device contract 2.1): transmit_pointer <= LM_CADR_CHAOS_TRANSMIT_LIMIT;
 * receive_size <= LM_CADR_CHAOS_BUFFER_WORDS; while receive_size is
 * nonzero, receive_pointer <= receive_size with equality exactly when
 * receive_empty is set, and CSR bit 15 is set.
 */

#include "lm/cadr_chaos.h"

#include <stddef.h>

#include "lm/state_layout.h"

/* Register addresses (devices.json chaosnet registers; device contract 9.1). */
#define REG_CSR 0764140u
#define REG_HOST_ADDRESS 0764142u /* read: host_address; write: the transmit buffer */
#define REG_RECEIVE 0764144u
#define REG_BIT_COUNT 0764146u
#define REG_OBSOLETE_150 0764150u
#define REG_TRANSMIT 0764152u /* read: host_address, and the packet is sent */
#define REG_OBSOLETE_154 0764154u
#define REG_OBSOLETE_156 0764156u

/* The CSR bits a write leaves alone: receiver clear, transmit done, lost count 11, CRC, receive done. */
#define CSR_KEPT UINT32_C(0144210)
#define LOW_16 UINT32_C(0177777)

/* The bit count with receive_size 0 (bit_count). */
#define BIT_COUNT_EMPTY UINT32_C(07777)

/* Word 2 of a packet is the header's destination (transmit). */
#define DESTINATION_WORD 2u

_Static_assert(LM_CADR_UNIBUS_CHAOS_FIRST == REG_CSR && LM_CADR_UNIBUS_CHAOS_LAST == REG_OBSOLETE_156,
               "the interface answers Unibus 764140-764156");
/* The record follows the CHAO block's field order, field by field. */
#define AT_WORD(field, word) (offsetof(lm_cadr_chao_t, field) == (word) * sizeof(uint32_t))
_Static_assert(AT_WORD(csr, LM_STATE_DEVS_CHAO_CSR) &&
                   AT_WORD(host_address, LM_STATE_DEVS_CHAO_HOST_ADDRESS) &&
                   AT_WORD(receive_size, LM_STATE_DEVS_CHAO_RECEIVE_SIZE) &&
                   AT_WORD(receive_pointer, LM_STATE_DEVS_CHAO_RECEIVE_POINTER) &&
                   AT_WORD(transmit_pointer, LM_STATE_DEVS_CHAO_TRANSMIT_POINTER) &&
                   AT_WORD(flags, LM_STATE_DEVS_CHAO_FLAGS) &&
                   AT_WORD(receive_buffer, LM_STATE_DEVS_CHAO_RECEIVE_BUFFER) &&
                   AT_WORD(transmit_buffer, LM_STATE_DEVS_CHAO_TRANSMIT_BUFFER),
               "the record follows the CHAO block's field order");
#undef AT_WORD

/* The request the interface holds (chaos_interrupt): derived from the CSR alone. */
static bool
chaos_request(const void *context, uint32_t *vector)
{
	uint32_t csr = ((const lm_cadr_chaos_t *)context)->state.csr;
	bool receive = (csr & LM_CADR_CHAOS_CSR_RECEIVE_DONE) && (csr & LM_CADR_CHAOS_CSR_RECEIVE_ENABLE);
	bool transmit =
	    (csr & LM_CADR_CHAOS_CSR_TRANSMIT_DONE) && (csr & LM_CADR_CHAOS_CSR_TRANSMIT_ENABLE);

	*vector = LM_CADR_CHAOS_VECTOR;
	return receive || transmit;
}

/*
 * Presents the request, if held, through the funnel. Presenting is
 * idempotent: the vector is always 270, and once it is accepted bit 15 is
 * set and a second presentation does nothing. So where the contract
 * presents twice in one operation (9.3 steps 4 and 6; 9.4's reception and
 * its end) the model presents once, at the end, when the request is held
 * if it was held at the earlier point.
 */
static void
present(lm_cadr_chaos_t *chaos)
{
	lm_cadr_interrupt_present(chaos->memory, LM_CADR_DEVICE_CHAOS);
}

/*
 * Taking a packet of count words, 1 to LM_CADR_CHAOS_BUFFER_WORDS, which
 * the caller has checked (receive). The words past count keep their
 * values; nothing reads them, since every read is below receive_size.
 */
static void
take_packet(lm_cadr_chao_t *s, const uint32_t *words, uint32_t count)
{
	for (uint32_t i = 0; i < count; i++)
		s->receive_buffer[i] = words[i];
	s->receive_size = count;
	s->receive_pointer = 0;
	s->flags &= ~LM_CADR_CHAOS_RECEIVE_EMPTY;
	s->csr |= LM_CADR_CHAOS_CSR_RECEIVE_DONE;
}

/*
 * The check word over words 0 to last (check_word): the ones' complement
 * of the end-around-carry sum of the words with their bytes swapped. At
 * most 10000 (octal) words of 16 bits sum below 2^28, so the sum cannot
 * overflow before it is folded.
 */
static uint32_t
check_word(const uint32_t *words, uint32_t last)
{
	uint32_t sum = 0;

	for (uint32_t i = 0; i <= last; i++)
		sum += ((words[i] & 0377u) << 8) | (words[i] >> 8);
	while (sum > LOW_16)
		sum = (sum & LOW_16) + (sum >> 16);
	return ~sum & LOW_16;
}

/*
 * A read of 764152 sends the packet (transmit). The pointer is at most
 * LM_CADR_CHAOS_TRANSMIT_LIMIT, so words p and p + 1 lie inside the buffer
 * and the packet's p + 2 words fit the receive buffer. The destination is
 * word 2 of the buffer whatever p is: with p below 2 it is a word of an
 * earlier packet, or the check word, as the contract states. A looped-back
 * packet's presentation is the one at the end (present()).
 */
static void
transmit(lm_cadr_chaos_t *chaos)
{
	lm_cadr_chao_t *s = &chaos->state;
	uint32_t p = s->transmit_pointer;
	uint32_t count = p + 2u;

	s->transmit_buffer[p] = s->host_address;
	s->transmit_buffer[p + 1u] = check_word(s->transmit_buffer, p);
	if ((s->csr & LM_CADR_CHAOS_CSR_LOOPBACK) ||
	    s->transmit_buffer[DESTINATION_WORD] == s->host_address)
		take_packet(s, s->transmit_buffer, count);
	else if (chaos->host.transmit != NULL)
		chaos->host.transmit(chaos->host.context, s->transmit_buffer, count);
	s->transmit_pointer = 0;
	s->csr |= LM_CADR_CHAOS_CSR_TRANSMIT_DONE;
	present(chaos);
}

/* A read of 764144 (receive_buffer). */
static uint32_t
read_received(lm_cadr_chao_t *s)
{
	uint32_t word;

	if (s->receive_pointer >= s->receive_size) {
		s->csr &= ~LM_CADR_CHAOS_CSR_RECEIVE_DONE;
		s->receive_size = 0;
		return 0;
	}
	word = s->receive_buffer[s->receive_pointer++];
	if (s->receive_pointer == s->receive_size)
		s->flags |= LM_CADR_CHAOS_RECEIVE_EMPTY;
	return word;
}

/* The CSR write (device contract 9.3), v the written bits. */
static void
write_csr(lm_cadr_chaos_t *chaos, uint32_t v)
{
	lm_cadr_chao_t *s = &chaos->state;

	s->csr = (s->csr & CSR_KEPT) | (v & ~CSR_KEPT & LOW_16);
	/* 1: the interface's reset. */
	if (s->csr & LM_CADR_CHAOS_CSR_RESET) {
		s->receive_pointer = 0;
		s->receive_size = 0;
		s->transmit_pointer = 0;
		s->csr &= ~(LM_CADR_CHAOS_CSR_RESET | LM_CADR_CHAOS_CSR_RECEIVE_DONE);
		s->csr |= LM_CADR_CHAOS_CSR_TRANSMIT_DONE;
	}
	/* 2: receiver clear. */
	if (v & LM_CADR_CHAOS_CSR_RECEIVER_CLEAR) {
		s->receive_pointer = 0;
		s->receive_size = 0;
		s->csr &= ~LM_CADR_CHAOS_CSR_RECEIVE_DONE;
	}
	/* 3: transmitter clear. */
	if (v & (LM_CADR_CHAOS_CSR_TRANSMIT_DONE | LM_CADR_CHAOS_CSR_TRANSMITTER_CLEAR)) {
		s->transmit_pointer = 0;
		s->csr &= ~LM_CADR_CHAOS_CSR_TRANSMIT_ABORTED;
		s->csr |= LM_CADR_CHAOS_CSR_TRANSMIT_DONE;
	}
	/* 4: receive enable; its presentation is step 6's (present()). */
	if (s->csr & LM_CADR_CHAOS_CSR_RECEIVE_ENABLE) {
		if (s->flags & LM_CADR_CHAOS_RECEIVE_EMPTY) {
			s->receive_pointer = 0;
			s->receive_size = 0;
		}
		if (s->receive_size != 0) {
			s->receive_pointer = 0;
			s->csr |= LM_CADR_CHAOS_CSR_RECEIVE_DONE;
		}
	}
	/* 5: transmit enable. */
	if (s->csr & LM_CADR_CHAOS_CSR_TRANSMIT_ENABLE)
		s->csr |= LM_CADR_CHAOS_CSR_TRANSMIT_DONE;
	/* 6. */
	present(chaos);
}

/* A write of 764142: one more word, or none past the limit (host_address_transmit). */
static void
append_word(lm_cadr_chao_t *s, uint32_t word)
{
	if (s->transmit_pointer < LM_CADR_CHAOS_TRANSMIT_LIMIT)
		s->transmit_buffer[s->transmit_pointer++] = word;
	s->csr &= ~LM_CADR_CHAOS_CSR_TRANSMIT_DONE;
}

static lm_cadr_device_result_t
chaos_access(void *context, uint32_t address, lm_cadr_cycle_t kind, uint32_t *value,
             lm_cadr_access_t *access)
{
	lm_cadr_chaos_t *chaos = context;
	lm_cadr_chao_t *s = &chaos->state;

	(void)access;
	if (address < LM_CADR_UNIBUS_CHAOS_FIRST || address > LM_CADR_UNIBUS_CHAOS_LAST)
		return LM_CADR_DEVICE_UNDECODED;
	if (kind == LM_CADR_CYCLE_WRITE) {
		switch (address) {
		case REG_CSR:
			write_csr(chaos, *value);
			return LM_CADR_DEVICE_OK;
		case REG_HOST_ADDRESS:
			append_word(s, *value & LOW_16);
			return LM_CADR_DEVICE_OK;
		case REG_OBSOLETE_154:
		case REG_OBSOLETE_156:
			return LM_CADR_DEVICE_UNIMPLEMENTED;
		default:
			return LM_CADR_DEVICE_OK; /* 764144-764152 drop it */
		}
	}
	switch (address) {
	case REG_CSR:
		*value = s->csr;
		break;
	case REG_HOST_ADDRESS:
		*value = s->host_address;
		break;
	case REG_RECEIVE:
		*value = read_received(s);
		break;
	case REG_BIT_COUNT:
		*value = s->receive_size != 0 ? 16u * s->receive_size - 1u : BIT_COUNT_EMPTY;
		break;
	case REG_TRANSMIT:
		*value = s->host_address;
		transmit(chaos);
		break;
	default:
		*value = 0; /* 764150, 764154, 764156 */
		break;
	}
	return LM_CADR_DEVICE_OK;
}

/* Power-on: CSR 0, receive_empty set, the rest 0 but host_address (power_on); the bus reset changes nothing. */
static void
chaos_reset(void *context, lm_cadr_reset_t kind)
{
	lm_cadr_chao_t *s = &((lm_cadr_chaos_t *)context)->state;

	if (kind != LM_CADR_RESET_POWER_ON)
		return;
	s->csr = 0;
	s->receive_size = 0;
	s->receive_pointer = 0;
	s->transmit_pointer = 0;
	s->flags = LM_CADR_CHAOS_RECEIVE_EMPTY;
	for (uint32_t i = 0; i < LM_CADR_CHAOS_BUFFER_WORDS; i++) {
		s->receive_buffer[i] = 0;
		s->transmit_buffer[i] = 0;
	}
}

bool
lm_cadr_chaos_init(lm_cadr_chaos_t *chaos, lm_cadr_memory_t *memory, uint32_t host_address,
                   const lm_cadr_chaos_host_t *host)
{
	if (chaos == NULL || memory == NULL || host == NULL || host_address > LOW_16)
		return false;
	chaos->memory = memory;
	chaos->host = *host;
	chaos->state.host_address = host_address;
	chaos_reset(chaos, LM_CADR_RESET_POWER_ON);
	return lm_cadr_memory_attach(memory, LM_CADR_DEVICE_CHAOS, chaos_access, chaos_reset,
	                             chaos_request, chaos);
}

lm_cadr_chaos_offer_t
lm_cadr_chaos_offer(lm_cadr_chaos_t *chaos, const uint32_t *words, uint32_t count)
{
	if (chaos == NULL || words == NULL || count == 0 || count > LM_CADR_CHAOS_BUFFER_WORDS)
		return LM_CADR_CHAOS_REFUSED;
	for (uint32_t i = 0; i < count; i++) {
		if (words[i] > LOW_16)
			return LM_CADR_CHAOS_REFUSED;
	}
	if ((chaos->state.flags & LM_CADR_CHAOS_RECEIVE_EMPTY) == 0)
		return LM_CADR_CHAOS_BUSY;
	take_packet(&chaos->state, words, count);
	present(chaos);
	return LM_CADR_CHAOS_TAKEN;
}
