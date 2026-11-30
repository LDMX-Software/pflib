#include "pflib/lpgbt/lpGBT_standard_configs.h"

namespace pflib {
namespace lpgbt {
namespace standard_config {

void setup_hcal_daq_gpio(pflib::lpGBT& lpgbt) {
  // setup the reset lines
  // each call configures the pin number, mode, and assigns a name
  // then we set an initial value (true = high, false = low)
  lpgbt.gpio_cfg_set(
      0, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "HGCROC2_HRST");
  lpgbt.gpio_cfg_set(
      1, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "HGCROC2_SRST");
  lpgbt.gpio_cfg_set(
      2, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "HGCROC1_HRST");
  lpgbt.gpio_cfg_set(
      4, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "HGCROC1_SRST");
  lpgbt.gpio_cfg_set(
      8, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "HGCROC_I2C_RST");
  lpgbt.gpio_cfg_set(
      11, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "TRIG_LPGBT_RSTB");

}  // end of setup_hcal_daq_gpio

void setup_hcal_daq(pflib::lpGBT& lpgbt) {
  setup_hcal_daq_gpio(lpgbt);
  lpgbt.gpio_set(0, true);
  lpgbt.gpio_set(1, true);
  lpgbt.gpio_set(2, true);
  lpgbt.gpio_set(4, true);
  lpgbt.gpio_set(8, true);
  lpgbt.gpio_set(11, true);

  // setup clocks
  lpgbt.setup_eclk(0, 320);  // HGCROC3_CLK320
  lpgbt.setup_eclk(1, 320);  // HGCROC0_CLK320
  lpgbt.setup_eclk(2, 320);  // HGCROC2_CLK320
  lpgbt.setup_eclk(3, 320);  // HGCROC1_CLK320
  lpgbt.setup_eclk(4, 320);  // ECON-T0_CLK320
  lpgbt.setup_eclk(6, 320);  // ECON-T1_CLK320
  lpgbt.setup_eclk(5, 320);  // ECON-D_CLK320
  lpgbt.setup_eclk(7, 40);   // REFCLK_TO_TRIG

  // setup fast commands
  lpgbt.setup_etx(0, true);  // HGCROC2_FCMD
  lpgbt.setup_etx(1, true);  // HGCROC0_FCMD
  lpgbt.setup_etx(2, true);  // HGCROC3_FCMD
  lpgbt.setup_etx(3, true);  // ECON-T0_FCMD
  lpgbt.setup_etx(4, true);  // ECON-D_FCMD
  lpgbt.setup_etx(5, true);  // ECON-T1_FCMD
  lpgbt.setup_etx(6, true);  // HGCROC1_FCMD

  // setup the one input...
  lpgbt.setup_erx(0, 0);

  // setup the EC link
  lpgbt.setup_ec(false, 4, false, 0, false, true, false, true);

  // finalize the setup
  lpgbt.finalize_setup();
}

void setup_hcal_trig_gpio(pflib::lpGBT& lpgbt) {
  // setup the reset lines
  lpgbt.gpio_cfg_set(
      2, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "BOARD_I2C_RST");
  lpgbt.gpio_cfg_set(
      4, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "HGCROC0_HRST");
  lpgbt.gpio_cfg_set(
      7, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "HGCROC0_SRST");
  lpgbt.gpio_cfg_set(
      6, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "HGCROC3_HRST");
  lpgbt.gpio_cfg_set(
      3, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "HGCROC3_SRST");
  lpgbt.gpio_cfg_set(
      9, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "BIAS_I2C_RST");
  lpgbt.gpio_cfg_set(
      8, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "ECON_HRST");

  lpgbt.gpio_cfg_set(
      11, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "ECON_SRST");

}  // end of setup_hcal_trig_gpio
void setup_hcal_trig(pflib::lpGBT& lpgbt) {
  setup_hcal_trig_gpio(lpgbt);

  lpgbt.gpio_set(2, true);
  lpgbt.gpio_set(3, true);
  lpgbt.gpio_set(4, true);
  lpgbt.gpio_set(6, true);
  lpgbt.gpio_set(7, true);
  lpgbt.gpio_set(8, true);
  lpgbt.gpio_set(9, true);
  lpgbt.gpio_set(11, true);

  // setup the high speed inputs
  for (int i = 0; i < 6; i++) {
    lpgbt.setup_erx(i, 0);
  }

  // make sure line driver's modulation current is high
  // and disable pre-emphasis
  lpgbt.setup_line_driver(127 /* modulation current */, false, false, 0);

  // finalize the setup
  lpgbt.finalize_setup();
}

void setup_erxtraining(pflib::lpGBT&, bool prbs_on) {
  /// TODO setup eRx for training mode
}

void setup_ecal_daq_gpio(pflib::lpGBT& lpgbt) {
  // SCL delay select of the motherboard, 0 is the shortest path
  lpgbt.gpio_cfg_set(
      0,
      lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLDOWN | lpGBT::GPIO_IS_STRONG,
      "M0_SCL_DELAY0");
  lpgbt.gpio_cfg_set(
      1,
      lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLDOWN | lpGBT::GPIO_IS_STRONG,
      "M0_SCL_DELAY1");
  lpgbt.gpio_cfg_set(
      4,
      lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLDOWN | lpGBT::GPIO_IS_STRONG,
      "M0_POWER_EN");
  lpgbt.gpio_cfg_set(
      5, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "M0_ROC_RE_Hb");
  lpgbt.gpio_cfg_set(
      6, lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLUP | lpGBT::GPIO_IS_STRONG,
      "M0_ROC_RE_Sb");
  lpgbt.gpio_cfg_set(
      7,
      lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLDOWN | lpGBT::GPIO_IS_STRONG,
      "M0_ECON_RE_Hb");
  lpgbt.gpio_cfg_set(
      8,
      lpGBT::GPIO_IS_OUTPUT | lpGBT::GPIO_IS_PULLDOWN | lpGBT::GPIO_IS_STRONG,
      "M0_ECON_RE_Sb");
}  // end of setup_ecal_daq_gpio

void setup_ecal_daq_adc(pflib::lpGBT& lpgbt) {
  // single module motherboard nets
  lpgbt.adc_name_set(0, "M0_PROBE_DC");     // S{1,2,3}_PROBE_DC
  lpgbt.adc_name_set(1, "M0_MON_REF");      // MGND, reads near zero
  lpgbt.adc_name_set(2, "M0_VMON_LDO_D");   // P1V5D / 2
  lpgbt.adc_name_set(3, "M0_VMON_LDO_A");   // P1V5A_UP / 2
  lpgbt.adc_name_set(4, "M0_VMON_LDO_A2");  // P1V5A_DW / 2
  lpgbt.adc_name_set(5, "M0_RTD");          // PT1000, read with READ_RTD
}  // end of setup_ecal_daq_adc

void setup_ecal(pflib::lpGBT& lpgbt, ECAL_lpGBT_Config mode) {
  setup_ecal_daq_gpio(lpgbt);
  if (mode == ECAL_lpGBT_Config::DAQ_SingleModuleMotherboard) {
    setup_ecal_daq_adc(lpgbt);
    lpgbt.gpio_set(4, true);
    lpgbt.gpio_set(5, true);
    lpgbt.gpio_set(6, true);
    lpgbt.gpio_set(7, true);
    lpgbt.gpio_set(8, true);

    lpgbt.setup_eclk(0, 320);  // MODULE0 CLK320
    lpgbt.setup_eclk(7, 40);   // REFCLK_TO_TRIG

    lpgbt.setup_etx(0, true);  // MODULE0 FCMD

    // setup the one input...
    lpgbt.setup_erx(0, 0);

    // setup the EC link
    lpgbt.setup_ec(false, 4, false, 0, false, true, false, true);

    // finalize the setup
    lpgbt.finalize_setup();
  }  // end condition on DAQ_SingleModuleMotherboard

  if (mode == ECAL_lpGBT_Config::TRIG_SingleModuleMotherboard) {
    // setup the high speed inputs
    for (int i = 0; i < 6; i++) {
      lpgbt.setup_erx(i, 0);
    }
    // make sure line driver's modulation current is high
    // and disable pre-emphasis
    lpgbt.setup_line_driver(127 /* modulation current */, false, false, 0);
    // finalize the setup
    lpgbt.finalize_setup();
  }  // end condition on TRIG_SingleModuleMotherboard
}  // end of setup_ecal

}  // namespace standard_config
}  // namespace lpgbt
}  // namespace pflib
