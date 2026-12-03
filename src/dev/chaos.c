/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The Chaosnet interface (docs/device-contract.md section 13): one CADR
 * interface on a cable of its own with no medium attached, so a
 * transmitted packet is dropped and only a `chaos` event fills the
 * receive buffer. Its registers (13.3), and the check of the
 * microcode's transmit words a loaded state carries (13.8). Numbers octal
 * unless marked decimal.
 *
 * State (13.2). The fields below are the interface; receive-done,
 * transmit-done and the interrupt request are derived from them and held
 * nowhere else. A loaded machine has no device record (13.8), so the
 * fields are unknown until a CSR write with the reset bit set makes every
 * one of them known.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/interp.h"
#include "dev_internal.h"
#include "lm/address_layout.h"
#include "lm/devices.h"
#include "lm/disk_layout.h"
#include "lm/interp_layout.h"

/* Register byte offsets from the CSR, Unibus 764140 (13.3). */
enum {
	REG_CSR = 0,
	REG_MY_ADDRESS = 2,      /* read: my address; write: write buffer */
	REG_READ_BUFFER = 4,
	REG_BIT_COUNT = 6,
	REG_START_TRANSMIT = 012
};

/* CSR bits (13.2, 13.3). */
#define CSR_ENABLES        060u      /* 4 receive, 5 transmit */
#define CSR_RECEIVE_ENABLE 020u
#define CSR_TRANSMIT_ENABLE 040u
#define CSR_RECEIVER_CLEAR 010u      /* bit 3 */
#define CSR_TRANSMIT_DONE  0200u     /* bit 7 */
#define CSR_RESET          020000u   /* bit 13 */
#define CSR_RECEIVE_DONE   0100000u  /* bit 15 */
#define CSR_UNSUPPORTED    0407u     /* bits 0, 1, 2 and 8 */

#define RX_MAX_WORDS LM_CHAOS_RX_MAX_WORDS  /* 255 decimal */
#define TX_MAX_WORDS LM_CHAOS_TX_MAX_WORDS  /* 253 decimal; provisional (13.11) */
#define BIT_COUNT_EMPTY 07777u
#define DEFAULT_ADDRESS 03050u  /* MIT-LISPM-1 (13.1) */

_Static_assert(RX_MAX_WORDS == LM_EVENT_CHAOS_MAX_WORDS,
    "a chaos event fills at most the receive buffer");

/* The microcode's transmit words in A-memory (13.2). */
#define A_RETRY_COUNT 0257u  /* A-CHAOS-TRANSMIT-RETRY-COUNT */
#define A_ABORTED     0260u  /* A-CHAOS-TRANSMIT-ABORTED */
#define RETRIES       3u

#define NO_RECORD "the Chaosnet interface's state is unknown: the state " \
	"has no device record and no reset write has set it (device contract " \
	"13.8)"

static struct chaos {
	const lm_t *vm;  /* the machine the devices are attached to */
	bool known;
	uint32_t enables;
	uint32_t rx_len;
	uint32_t rx_next;
	uint16_t rx_words[RX_MAX_WORDS];
	uint32_t tx_len;
	uint16_t tx_words[TX_MAX_WORDS];
	uint32_t address;
	uint32_t configured_address;  /* the boot parameter (13.1) */
} chaos;

/* --- The interface (13.2, 13.3) -------------------------------------------- */

static uint32_t
csr_read(void)
{
	return (chaos.rx_len > 0 ? CSR_RECEIVE_DONE : 0) |
	    (chaos.tx_len == 0 ? CSR_TRANSMIT_DONE : 0) | chaos.enables;
}

/*
 * The CSR write of 13.3, steps 1-5: NULL, or the refusal of step 1 with
 * nothing changed. A reset write makes an unknown state known.
 */
static const char *
csr_write(uint32_t v)
{
	if ((v & CSR_UNSUPPORTED) != 0)
		return "a Chaosnet CSR write sets bit 0, 1 (loop-back), 2 "
		    "(receive-all) or 8 (device contract 13.3)";
	if (!chaos.known) {
		if ((v & CSR_RESET) == 0)
			return NO_RECORD;
		chaos.known = true;
		chaos.address = chaos.configured_address;
	}
	chaos.enables = v & CSR_ENABLES;
	if ((v & CSR_RESET) != 0)
		chaos.rx_len = chaos.rx_next = chaos.tx_len = 0;
	if ((v & CSR_RECEIVER_CLEAR) != 0)
		chaos.rx_len = chaos.rx_next = 0;
	return NULL;
}

/*
 * The start-transmit read: with no medium attached (13.1) the packet,
 * tx_words followed by the source word, is dropped, and the transmitter
 * is idle again.
 */
static const char *
start_transmit(lm_q_t *word)
{
	if (chaos.tx_len == 0)
		return "a Chaosnet start-transmit read with no word written "
		    "(device contract 13.3)";
	chaos.tx_len = 0;
	*word = chaos.address;
	return NULL;
}

static const char *
write_buffer(uint32_t v)
{
	if (chaos.tx_len >= TX_MAX_WORDS)
		return "a Chaosnet write-buffer write past 253 words (decimal; "
		    "device contract 13.3)";
	chaos.tx_words[chaos.tx_len++] = (uint16_t)v;
	return NULL;
}

static const char *
read_buffer(lm_q_t *word)
{
	if (chaos.rx_next >= chaos.rx_len)
		return "a Chaosnet read-buffer read past the received words "
		    "(device contract 13.3)";
	*word = chaos.rx_words[chaos.rx_next++];
	return NULL;
}

const char *
lm_dev_chaos_access(lm_device_op_t op, uint32_t offset, lm_q_t *word)
{
	bool read = op == LM_DEVICE_READ;

	if (!chaos.known && (read || offset != REG_CSR))
		return NO_RECORD;
	switch (offset) {
	case REG_CSR:
		if (!read)
			return csr_write(*word & 0xffffu);
		*word = csr_read();
		return NULL;
	case REG_MY_ADDRESS:
		if (!read)
			return write_buffer(*word & 0xffffu);
		*word = chaos.address;
		return NULL;
	case REG_READ_BUFFER:
		return read ? read_buffer(word) : "a Chaosnet read-buffer write "
		    "(device contract 13.3)";
	case REG_BIT_COUNT:
		if (!read)
			return "a Chaosnet bit-count write (device contract 13.3)";
		*word = chaos.rx_len > 0 ? 16u * chaos.rx_len - 1u :
		    BIT_COUNT_EMPTY;
		return NULL;
	case REG_START_TRANSMIT:
		return read ? start_transmit(word) : "a Chaosnet start-transmit "
		    "write (device contract 13.3)";
	default:
		return "a Chaosnet register address with no register (device "
		    "contract 13.3)";
	}
}

void
lm_dev_chaos_unknown(const lm_t *vm)
{
	chaos = (struct chaos){.vm = vm, .address = DEFAULT_ADDRESS,
	    .configured_address = DEFAULT_ADDRESS};
}

void
lm_dev_chaos_power_on(const lm_t *vm)
{
	uint32_t address = chaos.configured_address;

	chaos = (struct chaos){.vm = vm, .known = true, .address = address,
	    .configured_address = address};
}

void
lm_dev_chaos_restore(const lm_device_record_t *r)
{
	chaos = (struct chaos){.vm = chaos.vm, .known = true,
	    .enables = r->chaos_enables, .rx_len = r->rx_len,
	    .rx_next = r->rx_next, .tx_len = r->tx_len,
	    .address = r->chaos_address,
	    .configured_address = chaos.configured_address};
	for (uint32_t i = 0; i < r->rx_len && i < RX_MAX_WORDS; i++)
		chaos.rx_words[i] = r->rx_words[i];
	for (uint32_t i = 0; i < r->tx_len && i < TX_MAX_WORDS; i++)
		chaos.tx_words[i] = r->tx_words[i];
}

/* The words past each length are zero in the record (state contract 2.3). */
bool
lm_dev_chaos_save(lm_device_record_t *r)
{
	if (!chaos.known)
		return false;
	r->chaos_address = chaos.address;
	r->chaos_enables = chaos.enables;
	r->rx_len = chaos.rx_len;
	r->rx_next = chaos.rx_next;
	r->tx_len = chaos.tx_len;
	for (uint32_t i = 0; i < LM_DEVICE_RECORD_BUFFER_SLOTS; i++) {
		r->rx_words[i] = i < chaos.rx_len ? chaos.rx_words[i] : 0;
		r->tx_words[i] = i < chaos.tx_len ? chaos.tx_words[i] : 0;
	}
	return true;
}

/* Whether vm's interface state is known: the devices are attached to vm. */
static bool
known_for(const lm_t *vm)
{
	return chaos.known && chaos.vm == vm;
}

bool
lm_chaos_set_address(uint32_t address)
{
	if (address == 0 || address > 0177777u)
		return false;
	chaos.configured_address = address;
	return true;
}

bool
lm_chaos_request(const lm_t *vm)
{
	return known_for(vm) &&
	    ((chaos.rx_len > 0 && (chaos.enables & CSR_RECEIVE_ENABLE) != 0) ||
	    (chaos.tx_len == 0 && (chaos.enables & CSR_TRANSMIT_ENABLE) != 0));
}

bool
lm_chaos_a_memory_valid(const lm_q_t *a_memory)
{
	uint32_t retries = a_memory[A_RETRY_COUNT];

	return a_memory[A_ABORTED] == 0 && (retries == 0 || retries == RETRIES);
}
