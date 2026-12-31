/* Copyright (c) 2026 Knifethrower
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "cdfor.h"

#include "ami/cd.h"
#include "cdi/label.h"

enum CdFor cdFor(const char* path) {
	struct AmiDisc disc;
	struct CdiLabel label;
	if (!cdOpen(&disc, path, 0)) {
		return CD_FOR_NONE;
	}
	enum CdFor const machine = cdiReadLabel(disc.with, &label) ? CD_FOR_CDI : cdForCdtv(&disc) ? CD_FOR_CDTV : CD_FOR_CD32;
	cdClose(&disc);
	return machine;
}
