#pragma once
#ifndef PFLIB_BITTWARE_ALIGNECONTAPX_H
#define PFLIB_BITTWARE_ALIGNECONTAPX_H

#include "pflib/bittware/APxTrig.h"

namespace pflib {

class Target;

namespace bittware {

/// word position measured on the ECal L0 module
static constexpr int ECAL_WORD_POSITION = 17;

/**
 * set the output word position of an ECON-T
 *
 * The APx aligners match whole words only, and their spy does not see the
 * link reset sent by the Bittware, so the position cannot be scanned as in
 * align_econ_lpgbt_word.
 *
 * @param[in] position same for all eTx, -1 for the known value
 */
void set_econt_word_position(Target* tgt, int iecon, bool is_hcal,
                             int position = -1);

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

/**
 * ECal lane of the APx that receives the TRIG fiber of an optical link
 *
 * ESA cabling, firmware with three lanes: L3, L0, L1. L2 has no lane.
 *
 * @return -1 if the link has no lane
 */
int apx_ecal_lane(int ilink);

/**
 * ECON-T of an ECal module as EcalEcontLayerHit in the APx firmware needs it:
 * Best Choice on six eTx with the sum of all trigger cells, only the eRx of
 * the active ROCs, the link reset pattern of the aligners
 */
void setup_ecal_econt(Target* tgt, int iecon, uint32_t link_reset_pattern);

/**
 * align_econ_rocs for an ECal ECON-T
 *
 * The phase training needs changing data, so the trigger pedestals and
 * thresholds of the ROCs are 0 while it runs.
 */
void align_ecal_econt_rocs(Target* tgt, int iecon);

/**
 * word alignment between an ECal ECON-T and its lane of the APx
 *
 * As align_econt_apx, always with a reset of the ECal decoders. The link
 * reset goes to all ECal layers, the aligners of all ECal lanes are re-armed.
 * Checks the sequence of the BX headers too.
 *
 * Sets the word position. The lpGBT can sample an eTx one bit earlier or later
 * from one bit alignment to the next, then this eTx gets the position next to
 * it.
 *
 * @param[in] position same for all eTx, -1 for the known value
 */
bool align_ecal_econt_apx(Target* tgt, APxTrig& apx, int ecal_lane, int iecon,
                          int position = -1);

}  // namespace bittware
}  // namespace pflib

#endif
