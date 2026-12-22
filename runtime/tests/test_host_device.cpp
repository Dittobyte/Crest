// SPDX-License-Identifier: GPL-3.0-or-later
// The handheld board rule of src/host_device.cpp (host_board_is_handheld), on the lower-cased SMBIOS product name and family.
#include "test_framework.h"
#include "nxrt/host_device.h"
NXTEST_GROUP(host_device)

NXTEST(steam_deck_by_product_name) {
    CHECK(nxrt::host_board_is_handheld("jupiter", "aerith"));    // Steam Deck LCD
    CHECK(nxrt::host_board_is_handheld("galileo", "sephiroth"));  // Steam Deck OLED
}

NXTEST(legion_go_models_by_family) {
    CHECK(nxrt::host_board_is_handheld("83e1", "legion go 8apu1"));    // Legion Go
    CHECK(nxrt::host_board_is_handheld("83n6", "legion go s 8apu1"));  // Legion Go S
    CHECK(nxrt::host_board_is_handheld("83n1", "legion go 8ahp2"));    // Legion Go 2
}

NXTEST(rog_ally_by_product_or_family) {   // from fefw-recomp #325 (metrist38), via Obelisk #307
    CHECK(nxrt::host_board_is_handheld("rog ally rc71l_rc71l", "rog ally"));
    CHECK(nxrt::host_board_is_handheld("rog ally x rc72la_rc72la", "rog ally"));
    CHECK(nxrt::host_board_is_handheld("", "rog ally"));
    CHECK(!nxrt::host_board_is_handheld("rog zephyrus g14", "rog zephyrus"));
    CHECK(!nxrt::host_board_is_handheld("system product name", "asus rog strix"));
}

NXTEST(desktops_and_laptops_are_not_handhelds) {
    CHECK(!nxrt::host_board_is_handheld("ms-7e12", "to be filled by o.e.m."));
    CHECK(!nxrt::host_board_is_handheld("82wq", "legion pro 7 16irx8h"));   // a Legion laptop is not a Legion Go
}

NXTEST(legion_go_by_version) {   // the Legion Go names its model in the version (Obelisk #436)
    CHECK(nxrt::host_board_is_handheld("83e1", "", "legion go 8apu1"));
    CHECK(nxrt::host_board_is_handheld("83n0", "legion go 8asp2"));   // Legion Go 2
    CHECK(!nxrt::host_board_is_handheld("82wq", "legion pro 7 16irx8h", "legion pro 7 16irx8h"));
}

NXTEST(rog_xbox_ally_and_msi_claw_by_product) {   // Obelisk #436
    CHECK(nxrt::host_board_is_handheld("rog xbox ally x rc73xa_rc73xa", ""));
    CHECK(nxrt::host_board_is_handheld("claw 8 ai+ a2vm", ""));
    CHECK(nxrt::host_board_is_handheld("claw a8 bz2em", ""));
    CHECK(!nxrt::host_board_is_handheld("vector gp68hx 13vh", "vector", "rev:1.0"));
    CHECK(!nxrt::host_board_is_handheld("", ""));
}
