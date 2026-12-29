#pragma once
#ifndef PFLIB_LINKRESETMASK_H
#define PFLIB_LINKRESETMASK_H

#include <stdexcept>

#include "pflib/FastControl.h"
#include "pflib/logging/Logging.h"

namespace pflib {

/**
 * link resets only to one optical link of an ECal card while it exists
 *
 * A link reset can cost the other layers their ECON-D alignment. The masks
 * survive power cycles of the layers, so they always go back to 0. Without
 * masks in the firmware (active() is false) nothing changes.
 */
class LinkResetMask {
  FastControl& fc_;
  bool active_{false};

 public:
  LinkResetMask(FastControl& fc, int ilink) : fc_{fc} {
    int lr, l1a, calib, resets;
    active_ = fc_.fc_get_masks(lr, l1a, calib, resets);
    if (active_) fc_.fc_set_masks(0xf & ~(1 << ilink), 0, 0, 0);
  }
  LinkResetMask(const LinkResetMask&) = delete;
  LinkResetMask& operator=(const LinkResetMask&) = delete;
  ~LinkResetMask() {
    if (not active_) return;
    try {
      fc_.fc_set_masks(0, 0, 0, 0);
    } catch (const std::exception& e) {
      auto the_log_{logging::get("link_reset_mask")};
      pflib_log(error) << "fast control masks not cleared: " << e.what();
    }
  }
  bool active() const { return active_; }
};

}  // namespace pflib

#endif
