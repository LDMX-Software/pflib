#pragma once

#include "../../pftool.h"

/**
 * TASKS.SETUP.HCAL_APX_TRIG
 *
 * Bring up the HCal trigger path on the APx after an APx load or an
 * HCal front-end power cycle, once the ECON-Ts are in RUNMODE and bit
 * aligned (scripts/esa26/econt-bringup.pfl). Replaces HcalTrig.py
 * status / align / LINK_ECON / check / load-lut / thresholds / rate.
 *
 * 1. optional: apply HcalDataRx and HighPeakTrigger settings from the
 *    run control trigger yaml (e.g. HcalTrigEsa26ConfigBase.yml)
 * 2. set AlignPattern and AlignCaptureWait, ResetDecoders, ArmAligners
 * 3. ECON-T link reset from the Bittware (DAQ.LINK_ECON)
 * 4. check: decoder ready, aligned, no FEC errors, equal BC0 counts
 * 5. load and verify the STC linearization LUT
 * 6. measure the OR rate of the high-peak trigger
 *
 * Needs trig_host in the target configuration.
 */
void hcal_apx_trig(Target* tgt);
