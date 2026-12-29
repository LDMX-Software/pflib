#include <bitset>
#include <memory>
#include <vector>

#include "pflib/ECON.h"
#include "pflib/LinkResetMask.h"
#include "pflib/Parameters.h"
#include "pflib/ROC.h"
#include "pflib/TRIG.h"
#include "pflib/Target.h"
#include "pflib/align_econ_lpgbt.h"
#include "pflib/align_econ_rocs.h"
#include "pflib/logging/Logging.h"

#ifdef USE_ROGUE
#include "pflib/bittware/align_econt_apx.h"
#endif

static pflib::logging::fixture f;
static auto the_log_{pflib::logging::get("pfalign-links")};

int main(int argc, char* argv[]) try {
  if (argc < 2 or (!strcmp(argv[1], "-h") or !strcmp(argv[1], "--help"))) {
    printf("\nUSAGE:\n");
    printf("   %s [-h | --help] config.yaml...\n\n", argv[0]);
    printf("OPTIONS:\n");
    printf("  -h|--help : print this help and exit\n");
    printf("\n");
    return 1;
  }

  std::vector<std::string> configs;
  for (int i = 1; i < argc; i++) {
    std::string arg{argv[i]};
    configs.push_back(arg);
  }

  for (const auto& config : configs) {
    pflib::Parameters configuration;
    configuration.from_yaml(config, true);

    // any pftool settings?

    if (not configuration.exists("target")) {
      PFEXCEPTION_RAISE("BadConf", "Need to specify a 'target'.");
    }

    auto target{configuration.get<pflib::Parameters>("target")};

    if (not target.exists("type")) {
      PFEXCEPTION_RAISE("BadConf", "Need to specify 'type' of target.");
    }

    // construct target
    auto target_type{target.get<std::string>("type")};
    bool is_hcal = false;
    bool on_zcu = false;
    // ECal lane on the APx, -1 for none
    int trig_lane = -1;
    int ecal_ilink = -1;
    std::unique_ptr<pflib::Target> tgt;
    if (target_type == "Fiberless" or target_type == "HcalFMC") {
      PFEXCEPTION_RAISE("BadConf",
                        "There are no ECONs on fiberless targets to align.");
    } else if (target_type == "HcalBackplaneZCU") {
      is_hcal = true;
      on_zcu = true;
      auto ilink = target.get<int>("ilink");
      auto boardmask = target.get<int>("boardmask", 0xf);
      tgt.reset(pflib::makeTargetHcalBackplaneZCU(ilink, boardmask));
    } else if (target_type == "EcalSMMZCU") {
      on_zcu = true;
      auto ilink = target.get<int>("ilink");
      auto rocmask = target.get<int>("rocmask", 0x3f);
      tgt.reset(pflib::makeTargetEcalSMMZCU(ilink, rocmask));
    } else if (target_type == "HcalBackplaneBittware") {
#ifdef USE_ROGUE
      // need ilink to be in configuration
      is_hcal = true;
      auto ilink = target.get<int>("ilink");
      auto boardmask = target.get<int>("boardmask", 0xf);
      auto dev = target.get<std::string>("dev", "/dev/datadev_0");
      auto trig_host = target.get<std::string>("trig_host", "");
      auto trig_port = target.get<int>("trig_port", 8192);
      tgt.reset(pflib::makeTargetHcalBackplaneBittware(
          ilink, boardmask, dev.c_str(), trig_host, trig_port));
#else
      pflib_log(fatal) << "Target type '" << target_type << "' requires Rogue.";
      return 1;
#endif
    } else if (target_type == "EcalSMMBittware") {
#ifdef USE_ROGUE
      // need ilink to be in configuration
      auto ilink = target.get<int>("ilink");
      auto dev = target.get<std::string>("dev", "/dev/datadev_0");
      auto rocmask = target.get<int>("rocmask", 0x3f);
      auto trig_host = target.get<std::string>("trig_host", "");
      auto trig_port = target.get<int>("trig_port", 8192);
      ecal_ilink = ilink;
      trig_lane =
          target.get<int>("trig_lane", pflib::bittware::apx_ecal_lane(ilink));
      tgt.reset(pflib::makeTargetEcalSMMBittware(ilink, rocmask, dev.c_str(),
                                                 trig_host, trig_port));
#else
      pflib_log(fatal) << "Target type '" << target_type << "' requires Rogue.";
      return 1;
#endif
    } else {
      PFEXCEPTION_RAISE("BadConf",
                        "Unrecognized target type '" + target_type + "'.");
    }

    // ROC I2C settings, as in pftool
    if (target.exists("roc_i2c_khz")) {
      auto khz = target.get<int>("roc_i2c_khz");
      for (int i_roc : tgt->roc_ids()) tgt->roc(i_roc).setBusSpeed(khz);
    }
    if (target.exists("roc_i2c_scl_push_pull")) {
      bool pp = target.get<int>("roc_i2c_scl_push_pull") != 0;
      for (int i_roc : tgt->roc_ids()) tgt->roc(i_roc).setSCLPushPull(pp);
    }

    // the other ECal layers of the card keep their alignment
    std::unique_ptr<pflib::LinkResetMask> only_this_layer;
    if (ecal_ilink >= 0) {
      only_this_layer =
          std::make_unique<pflib::LinkResetMask>(tgt->fc(), ecal_ilink);
      if (not only_this_layer->active()) {
        pflib_log(warn) << "no fast control masks in this firmware, check the "
                           "ECON-Ds of the other layers afterwards";
      }
    }

    auto trig = tgt->trig(0);
    bool on_apx = false;
#ifdef USE_ROGUE
    auto apx = dynamic_cast<pflib::bittware::APxTrig*>(trig);
    on_apx = (apx != nullptr);
    if (on_apx and not is_hcal and
        (trig_lane < 0 or trig_lane >= apx->n_ecal_lanes())) {
      pflib_log(fatal) << "no lane for this ECal layer on the APx (trig_lane "
                       << trig_lane << ", firmware has " << apx->n_ecal_lanes()
                       << " ECal lanes)";
      return 1;
    }
#endif

    // basic configuration of ECONs

    // up to 12 eRx on up to 3 ECONs
    std::vector<std::bitset<12>> erx_enable(3);
    for (int roc : tgt->roc_ids()) {
      // get the routing of the DATA path
      // assuming that the ECON-D is index 0
      auto [lo_erx, hi_erx] = tgt->getHardwareRocErxMappingDAQ().at(roc);
      erx_enable[0].set(lo_erx);
      erx_enable[0].set(hi_erx);

      // get the routing for the TRIG path
      auto [i_econ, erx_ls] = tgt->getHardwareRocErxMappingTRG().at(roc);
      for (int erx : erx_ls) {
        erx_enable[i_econ].set(erx);
      }
    }

    static constexpr uint32_t LINK_RESET_PATTERN = 0x526;
    static constexpr uint32_t IDLE_PATTERN = 0x1277cc;

    // now that we know which eRx should be enable for each ECON
    // let's configure the ECONs
    bool fail = false;
    for (int iecon : tgt->econ_ids()) {
      pflib_log(info) << "ECON " << iecon
                      << " eRx enable: " << erx_enable[iecon];

      if (not erx_enable[iecon].any()) {
        pflib_log(info) << "ECON " << iecon << " has no active eRx, skipping";
        continue;
      }

      std::map<std::string, std::map<std::string, uint64_t>> parameters;
      for (int ierx{0}; ierx < 12; ierx++) {
        parameters["ERX"][std::to_string(ierx) + "_ENABLE"] =
            erx_enable[iecon].test(ierx);
      }
      parameters["FORMATTERBUFFER"]["GLOBAL_LINK_RESET_PATTERN"] =
          LINK_RESET_PATTERN;
      uint64_t active_etx_bitmask = 0b1;
      if (iecon == 0) {
        // assuming that the ECON-D is index 0
        parameters["FORMATTERBUFFER"]["GLOBAL_IDLE_PATTERN"] = IDLE_PATTERN;
        parameters["ROCDAQCTRL"]["GLOBAL_ACTIVE_ERXS"] =
            erx_enable[iecon].to_ulong();
      } else if (is_hcal) {
        active_etx_bitmask = 0b111;
      } else {
        active_etx_bitmask = 0b111111;
      }
      parameters["FORMATTERBUFFER"]["GLOBAL_ACTIVE_ETXS"] = active_etx_bitmask;

      // Hcal needs to invert the eTx output from the ECONs
      // ETX.nn_INVERT_DATA: 1
      // leave it as its default 0 for the Ecal
      uint64_t invert_etx_data = (is_hcal ? 1 : 0);
      for (int etx{0}; etx < 12; etx++) {
        if ((active_etx_bitmask >> etx) & 0b1) {
          parameters["ETX"][std::to_string(etx) + "_INVERT_DATA"] =
              invert_etx_data;
        }
      }

      pflib::ECON& econ{tgt->econ(iecon)};

      // LOAD the necessary link configuration onto the chip
      econ.applyParameters(parameters);
#ifdef USE_ROGUE
      // the APx checks the BX headers of the Best Choice format
      if (on_apx and not is_hcal and iecon != 0) {
        pflib::bittware::setup_ecal_econt(tgt.get(), iecon, LINK_RESET_PATTERN);
      }
#endif

      usleep(100);

      // put the ECON into RUNMODE
      int edgesel = (is_hcal ? 0 : 1);
      int invertfcmd = (is_hcal ? 1 : 0);
      econ.setRunMode(true, edgesel, invertfcmd);

      // put the ROCs into RUNMODE
      for (int iroc : tgt->roc_ids()) {
        tgt->roc(iroc).setRunMode(true);
      }

      // from experience, I've noticed that the ECON
      // takes a bit longer to get ready than the ROCs
      // so we watch the ECON and wait for it to be ready
      bool not_ready = true;
      int n_seconds{0};
      do {
        sleep(1);
        not_ready = (not econ.isRunMode());
        n_seconds++;
      } while (not_ready and n_seconds < 10);

      tgt->econ(iecon).print_status();

      if (not_ready) {
        pflib_log(fatal) << "Unable to get ECON " << iecon << " into RUNMODE";
        fail = true;
      }
    }
    if (fail) return 1;

    // make sure the TRIG capture firmware is well configured
    if (trig == nullptr) {
      pflib_log(warn)
          << "no TRIG interface available, word alignment between "
             "ECON-T and TRIG lpGBT is not possible with this program";
    } else {
      int delay;
      uint16_t pattern;
      uint8_t elinks_to_ignore;
      bool bypass_pattern;
      trig->get_alignment_setup(delay, pattern, elinks_to_ignore,
                                bypass_pattern);
      int new_delay = delay;
      if (delay == 0) {
        // capture delay of 0 will /not/ work and is the default
        // of a newly-loaded firmware, update to a reasonable default
        // 30 was from when the backplane was on the same table as the ZCU
        // we also have used 42 after moving the backplane to the dark room
        // and using much longer optical fibers
        static const int DEFAULT_CAPTURE_DELAY = 42;
        new_delay = DEFAULT_CAPTURE_DELAY;
      }
      if (pattern == 0) {
        pattern = LINK_RESET_PATTERN;
      }
      // the APx aligns by matching the pattern, so it cannot be bypassed
      if (on_apx) bypass_pattern = false;
      trig->setup_alignment(new_delay, pattern, elinks_to_ignore,
                            bypass_pattern);
      pflib_log(info) << "trig align delay: " << new_delay << " pattern: 0x"
                      << std::hex << pattern << std::dec;
    }

    // now that the ECONs are in RUNMODE
    // let's do alignment
    for (int iecon : tgt->econ_ids()) {
      if (not erx_enable[iecon].any()) {
        pflib_log(info) << "ECON " << iecon << " has no active eRx, skipping";
        continue;
      }

      // align bits and words between ECON and ROCs
#ifdef USE_ROGUE
      if (on_apx and not is_hcal and iecon != 0) {
        pflib::bittware::align_ecal_econt_rocs(tgt.get(), iecon);
      } else {
        align_econ_rocs(tgt.get(), iecon, on_zcu);
      }
#else
      align_econ_rocs(tgt.get(), iecon, on_zcu);
#endif

      // align bits between ECON and lpGBT
      align_econ_lpgbt_bit(tgt.get(), iecon, false, is_hcal);

      // word alignment between ECON and lpGBT requires
      // ability to capture words from the lpGBT, only
      // possible for DATA path or TRIG path on ZCU,
      // the APx aligns all ECON-Ts together after this loop
      if (iecon == 0 or on_zcu) {
        align_econ_lpgbt_word(tgt.get(), iecon, false,
                              (iecon == 0) ? IDLE_PATTERN : LINK_RESET_PATTERN,
                              is_hcal);
#ifdef USE_ROGUE
      } else if (on_apx) {
        pflib::bittware::set_econt_word_position(tgt.get(), iecon, is_hcal);
#endif
      } else {
        pflib_log(warn) << "unable to word-align ECON " << iecon
                        << " with its TRIG lpGBT";
      }
    }

#ifdef USE_ROGUE
    if (on_apx) {
      bool aligned =
          is_hcal ? pflib::bittware::align_econt_apx(tgt.get(), *apx, true)
                  : pflib::bittware::align_ecal_econt_apx(tgt.get(), *apx,
                                                          trig_lane, 1);
      if (not aligned) {
        pflib_log(fatal) << "unable to word-align the ECON-Ts with the APx";
        return 1;
      }
      pflib_log(info) << "ECON-Ts word-aligned with the APx";
    }
#endif
  }

  return 0;
} catch (const pflib::Exception& e) {
  pflib_log(fatal) << "[" << e.name() << "]: " << e.message();
  return 126;
} catch (const std::runtime_error& e) {
  pflib_log(fatal) << e.what();
  return 127;
}
