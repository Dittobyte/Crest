// SPDX-License-Identifier: GPL-3.0-or-later
extern int nxmod_init(void);
int nxmod_early(void) { return nxmod_init(); }
