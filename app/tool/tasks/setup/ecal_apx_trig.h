#pragma once

#include "../../pftool.h"

/**
 * TASKS.SETUP.ECAL_APX_TRIG
 *
 * Set up the trigger path of one ECal layer up to the APx. Needed after
 * every power cycle or hard reset of the layer, once the ROCs and the ECON-D
 * are configured, and at the high voltage and clock phase of the run, the
 * pedestals depend on them.
 *
 * 1. configure the ECON-T and put it into RUNMODE
 * 2. bit alignment ECON-T to lpGBT, input alignment ROCs to ECON-T with the
 *    link resets of the other layers masked
 * 3. trigger registers of the ROCs: sums of 9, pedestals, ADC threshold
 * 4. switch off trigger cells: inactive ROCs and a list
 * 5. word alignment with the lane on the APx and check of the lane
 * 6. layer threshold on the APx, rate of the layer hits
 *
 * The threshold on the APx lasts until the next run control Configure, the
 * rest stays. Needs trig_host in the target configuration and APx firmware
 * with ECal lanes. Not while run control is connected.
 */
void ecal_apx_trig(Target* tgt);
