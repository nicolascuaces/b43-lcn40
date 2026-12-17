/* SPDX-License-Identifier: GPL-2.0 */
#ifndef B43_PHY_LCN40_H_
#define B43_PHY_LCN40_H_

#include "phy_common.h"
#include "lcn40/lcn40.h"

struct firmware;

struct b43_phy_lcn40 {
	/* Private data file b43/lcn40phy_rev3.fw and its parsed view. */
	const struct firmware *data;
	struct lcn40_fw fw;
	/* Portable core; core.hw == NULL until attached. */
	struct lcn40_hw hw;
	struct lcn40 core;
	unsigned int since_cal;	/* seconds since the last TX calibration */
};

extern const struct b43_phy_operations b43_phyops_lcn40;

#endif /* B43_PHY_LCN40_H_ */
