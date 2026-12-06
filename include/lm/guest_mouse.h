/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Where System 100's microcode 323 keeps the mouse cursor in A memory
 * (profiles/100/evidence/mouse-position.md, Addresses; octal). A host
 * reads these words between slices to track an absolute pointer by closed
 * loop; the currency rule it applies to them is that file's "Reading
 * between slices". The machine itself never reads them by name: they are
 * guest conventions, not CADR hardware.
 */

#ifndef LM_GUEST_MOUSE_H
#define LM_GUEST_MOUSE_H

/*
 * A-MOUSE-CURSOR-STATE: a fixnum, read by its 24-bit pointer field: 0
 * while tracking is off, 1 to 3 the cursor's drawing state.
 */
#define LM_GUEST_A_MOUSE_CURSOR_STATE 0115u
/* A-MOUSE-X, A-MOUSE-Y: the cursor's reference point, fixnums in mouse-sheet pixels. */
#define LM_GUEST_A_MOUSE_X 0116u
#define LM_GUEST_A_MOUSE_Y 0117u
/* A-MOUSE-LAST-H1, -H2: the words of 764104 and 764106 at the microcode's last reading. */
#define LM_GUEST_A_MOUSE_LAST_H1 0552u
#define LM_GUEST_A_MOUSE_LAST_H2 0553u

#endif
