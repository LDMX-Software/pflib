#pragma once
#ifndef PFLIB_BITTWARE_ALIGNECONTAPX_H
#define PFLIB_BITTWARE_ALIGNECONTAPX_H

#include "pflib/bittware/APxTrig.h"

namespace pflib {

class Target;

namespace bittware {

/**
 * set the output word position of an HCal ECON-T
 *
 * The APx aligners match whole words only, and their spy does not see the
 * link reset sent by the Bittware, so the position cannot be scanned as in
 * align_econ_lpgbt_word.
 */
void set_econt_word_position(Target* tgt, int iecon);

/**
 * word alignment between the HCal ECON-Ts and the APx
 *
 * Arms the APx aligners, sends the ECON-T link reset from the Bittware and
 * checks every lane: decoder ready, aligned, no FEC errors, equal BC0 counts.
 * The ECON-Ts need to be in RUNMODE and bit aligned. If the first try fails,
 * it is repeated once with a reset of the lpGBT decoders.
 *
 * @param[in] reset_decoders reset the lpGBT decoders in the first try too,
 * needed after a front-end power cycle
 * @return true if all lanes are aligned
 */
bool align_econt_apx(Target* tgt, APxTrig& apx, bool reset_decoders);

}  // namespace bittware
}  // namespace pflib

#endif
