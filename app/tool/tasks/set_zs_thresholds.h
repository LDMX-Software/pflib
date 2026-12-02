#pragma once

#include "../pftool.h"

/*
 * TASKS.SET_ZS_THRESHOLDS
 *
 * Set the ECON-D zero suppression threshold of every channel to its
 * pedestal plus a margin, c = round(pedestal) + T, with T one value or per
 * ROC ("roc:T,..."). The pedestal comes from a 1-sample pass-through
 * pedestal run (RUN) or from expected_pedestal of a calibration set (CALIB).
 * Channels in an optional mask file (<eRx>_ZS_MASK_I_<slot>: 1 under ZS)
 * and the calib slot (18) stay suppressed. A short ZS run then reports the
 * kept channels per ROC. The settings are written to a YAML file that the
 * YAML source applies again; PT goes back to pass-through. Only the ROCs in
 * the rocmask are touched.
 *
 * The ZS pages are only in the econd::with_zs register map, so ECON.POKE
 * and ECON.LOAD cannot reach them.
 */
void set_zs_thresholds(Target* tgt);
