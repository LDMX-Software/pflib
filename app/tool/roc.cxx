/**
 * @file roc.cxx
 * ROC menu commands and support functions
 */
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <functional>
#include <sstream>

#include "pflib/packing/Hex.h"
#include "pftool.h"
ENABLE_LOGGING();

/**
 * Simply print the currently selective ROC so that user is aware
 * which ROC they are interacting with by default.
 *
 * @param[in] pft active target (not used)
 */
static void roc_render(Target* pft) {
  printf(" Active ROC: %d\n", pftool::state.iroc);
}

/**
 * Extra instruction for user
 */
static void roc_expert_render(Target* tgt) {
  roc_render(tgt);
  std::cout << "This menu avoids using the 'compiler' to translate parameter "
               "names into\n"
               "register values and instead allows you to read/write registers "
               "directly.\n";
}

/**
 * ROC.EXPERT menu commands
 *
 * Detailed interaction with ROC doing things like interacting
 * with the registers that hold the HGCROC parameters without
 * using the compiler
 *
 * ## Commands
 * - PAGE : print a page of raw registers pflib::ROC::readPage
 * - POKE : set a specific register to a specific value pflib::ROC::setValue
 * - LOAD : load a CSV of register values onto chip pflib::ROC::loadRegisters
 * - DUMP : dump HGCROC registers to CSV pflib::ROC::dumpSettings with
 * decompile=false
 * - DIRECT_ACCESS_PARAMETERS : prints all direct access parameters in the ROC
 * - GET_DIRECT_ACCESS : print direct access parameters and their values
 * - SET_DIRECT_ACCESS : set direct access parameter to specific value
 */
static void roc_expert(const std::string& cmd, Target* tgt) {
  auto roc = tgt->roc(pftool::state.iroc);
  static int page{0}, len{8}, entry{0};
  if (cmd == "PAGE") {
    page = pftool::readline_int("Which page? ", page);
    len = pftool::readline_int("Length?", len);
    std::vector<uint8_t> v = roc.readPage(page, len);
    for (int i = 0; i < int(v.size()); i++) printf("%02d : %02x\n", i, v[i]);
  }
  if (cmd == "POKE") {
    page = pftool::readline_int("Which page? ", page);
    entry = pftool::readline_int("Offset: ", entry);
    int value = pftool::readline_int("New value: ");

    roc.setValue(page, entry, value);
  }
  if (cmd == "LOAD") {
    std::cout << "\n"
                 " --- This command expects a CSV file with columns "
                 "[page,offset,value]\n"
                 " --- or a IHEX file written by ROC.DUMP_IMAGE\n"
              << std::flush;
    std::string fname = pftool::readline("Filename: ");
    bool is_csv = fname.ends_with(".csv");
    if (not is_csv and not fname.ends_with(".ihex")) {
      is_csv = pftool::readline_bool(
          "Unrecognized file extension. Should we treat it as a CSV (y) or "
          "IHEX (n)? ",
          true);
    }
    if (tgt->nrocs() > 1) {
      bool apply_to_all = pftool::readline_bool(
          "Apply this same file to all the ROCs (Y) or just to the selected "
          "i_roc = " +
              std::to_string(pftool::state.iroc) + "? ",
          false);
      if (apply_to_all) {
        for (int iroc : tgt->roc_ids()) {
          pflib_log(info) << "starting load for ROC" << iroc;
          tgt->roc(iroc).loadSettings(fname, is_csv);
          pflib_log(info) << "load for ROC" << iroc << " complete";
        }
      } else {
        pflib_log(info) << "starting load";
        roc.loadSettings(fname, is_csv);
        pflib_log(info) << "load complete";
      }
    } else {
      pflib_log(info) << "starting load";
      roc.loadSettings(fname, is_csv);
      pflib_log(info) << "load complete";
    }
  }
  if (cmd == "DUMP") {
    std::string fname = pftool::readline_path(
        "hgcroc_" + std::to_string(pftool::state.iroc) + "_settings");
    bool is_csv = pftool::readline_bool(
        "Should we write the registers into CSV or IHEX? ", false);
    pflib_log(info) << "starting dump";
    roc.dumpSettings(fname + (is_csv ? ".csv" : ".ihex"),
                     false /*should_decompile*/, is_csv);
    pflib_log(info) << "dump complete";
  }
  if (cmd == "DIRECT_ACCESS_PARAMETERS") {
    for (const auto& name : roc.getDirectAccessParameters()) {
      std::cout << "  " << name << "\n";
    }
    std::cout << std::flush;
  }
  if (cmd == "GET_DIRECT_ACCESS") {
    auto options = roc.getDirectAccessParameters();
    auto name =
        pftool::readline("Direct Access Parameter to Read: ", options, "all");
    if (name == "all") {
      for (auto name : roc.getDirectAccessParameters()) {
        printf("  %10s = %d\n", name.c_str(), roc.getDirectAccess(name));
      }
    } else {
      printf("  %10s = %d\n", name.c_str(), roc.getDirectAccess(name));
    }
  }
  if (cmd == "SET_DIRECT_ACCESS") {
    auto options = roc.getDirectAccessParameters();
    auto name = pftool::readline("Direct Access Parameter to Set: ", options);
    bool val = pftool::readline_bool("On/Off: ", true);
    roc.setDirectAccess(name, val);
  }
}

/**
 * ROC menu commands
 *
 * When necessary, the ROC interaction object pflib::ROC is created
 * via pflib::Target::roc with the currently active roc.
 *
 * ## Commands
 * - STATUS : print the status of the active ROC
 * - HARDRESET : pflib::Target::hardResetROCs
 * - SOFTRESET : pflib::Target::softResetROC
 * - RUNMODE : enable run mode on the ROC
 * - RUNMODE_ALL : enable run mode on all ROCs
 * - IROC : Change which ROC to focus on
 * - PAGE : pflib::ROC::readPage
 * - PARAM_NAMES : Use pflib::parameters to get list ROC parameter names
 * - POKE : pflib::ROC::setValue
 * - LOAD : pflib::ROC::loadParameters
 * - VERIFY : pflib::ROC::compareParameters with the calibration set,
 *   optionally on top of the defaults after a hard reset
 * - SAVE_IMAGES : pflib::ROC::dumpSettings to IHEX for all ROCs
 * - VERIFY_IMAGE : pflib::ROC::compareImage for all ROCs
 * - DUMP : pflib::ROC::dumpSettings with decompile=true
 *
 * @param[in] cmd ROC command
 * @param[in] pft active target
 */
/**
 * Load a calibration set onto the ROCs of this target
 *
 * The file holds an optional `base` settings file applied to every ROC,
 * one `rocN` block of settings per ROC, `masks` (rocN -> mask parameter
 * -> list of channels) and an optional `fc.calib_delay`. Other keys
 * (meta, expected_pedestal) are bookkeeping and ignored here.
 */
using Settings = std::map<std::string, std::map<std::string, uint64_t>>;

static YAML::Node load_calib(const std::string& fname) {
  try {
    return YAML::LoadFile(fname);
  } catch (const YAML::Exception& e) {
    PFEXCEPTION_RAISE("BadFile", "Unable to load calibration " + fname);
  }
}

/**
 * Settings of a calibration set per ROC in the order they are applied:
 * base, rocN block, masks. Empty layers are left out.
 */
static std::map<int, std::vector<Settings>> calib_layers(
    Target* pft, const std::string& fname) {
  YAML::Node calib = load_calib(fname);
  auto ids = pft->roc_ids();
  auto roc_id = [&](const std::string& key) {
    int i_roc = std::stoi(key.substr(3));
    if (std::find(ids.begin(), ids.end(), i_roc) == ids.end()) {
      PFEXCEPTION_RAISE("BadConf", fname + " has " + key +
                                       " which is not a ROC of this target");
    }
    return i_roc;
  };
  auto compiler = [&](int i_roc) {
    return pflib::Compiler::get(pft->roc(i_roc).type());
  };

  std::map<int, std::vector<Settings>> layers;
  if (calib["base"] and not calib["base"].IsNull()) {
    auto base = calib["base"].as<std::string>();
    for (int i_roc : ids) {
      Settings s;
      compiler(i_roc).extract(std::vector<std::string>{base}, s);
      if (not s.empty()) layers[i_roc].push_back(s);
    }
  }
  for (const auto& entry : calib) {
    auto key = entry.first.as<std::string>();
    if (key.rfind("roc", 0) != 0) continue;
    int i_roc = roc_id(key);
    Settings s;
    compiler(i_roc).extract(entry.second, s);
    if (not s.empty()) layers[i_roc].push_back(s);
  }
  if (calib["masks"]) {
    for (const auto& roc_masks : calib["masks"]) {
      auto key = roc_masks.first.as<std::string>();
      int i_roc = roc_id(key);
      Settings masks;
      for (const auto& mask : roc_masks.second) {
        auto param = mask.first.as<std::string>();
        for (int ch : mask.second.as<std::vector<int>>()) {
          masks["CH_" + std::to_string(ch)][param] = 1;
        }
      }
      if (not masks.empty()) layers[i_roc].push_back(masks);
    }
  }
  return layers;
}

static void apply_calib(Target* pft, const std::string& fname) {
  for (const auto& [i_roc, layers] : calib_layers(pft, fname)) {
    pflib_log(info) << "loading " << layers.size() << " calibration layers"
                    << " onto ROC " << i_roc;
    for (const auto& s : layers) pft->roc(i_roc).applyParameters(s);
  }
  YAML::Node calib = load_calib(fname);
  if (calib["fc"] and calib["fc"]["calib_delay"]) {
    int delay = calib["fc"]["calib_delay"].as<int>();
    int og_delay;
    bool follow;
    pft->fc().fc_get_setup_calib(og_delay, follow);
    pft->fc().fc_setup_calib(delay, follow);
    pflib_log(info) << "calib delay " << og_delay << " -> " << delay;
  }
}

/**
 * Compare every ROC of the target with what it should hold
 *
 * Prints each register that differs with the parameters in it and ends
 * with one line for scripts:
 * `VERIFY_CONFIG OK|FAIL|REPAIRED rocs=N bad_rocs=M registers=K repaired=R`.
 * A ROC that does not answer counts as bad. With repair, the registers
 * that differ are rewritten and all ROCs are compared again, since a
 * garbled I2C address can land a write on another ROC, up to MAX_REPAIRS
 * times, since a rewrite can stray as well.
 *
 * @param[in] compare returns the differences of one ROC
 * @param[in] repair rewrite the registers that differ
 * @return true if all ROCs match at the end
 */
static const int MAX_REPAIRS = 3;

static bool verify_rocs(
    Target* pft,
    const std::function<pflib::ROC::RegisterDiff(pflib::ROC&, int)>& compare,
    bool repair) {
  int n_bad_rocs{0}, n_regs{0}, n_repaired{0};
  for (int pass{0}; pass <= (repair ? MAX_REPAIRS : 0); pass++) {
    n_bad_rocs = 0;
    n_regs = 0;
    int n_rewritten{0};
    for (int i_roc : pft->roc_ids()) {
      auto& roc{pft->roc(i_roc)};
      try {
        auto diff = compare(roc, i_roc);
        int n{0};
        for (const auto& [page, regs] : diff) {
          for (const auto& [reg, vals] : regs) {
            auto [got, want] = vals;
            std::string names;
            for (const auto& name : roc.describe(page, reg, got ^ want)) {
              names += " " + name;
            }
            pflib_log(warn)
                << "ROC " << i_roc << " page " << page << " reg " << reg
                << ": chip " << pflib::packing::hex(got) << " want "
                << pflib::packing::hex(want) << " [" << names << " ]";
            n++;
          }
        }
        pflib_log(info) << "ROC " << i_roc << ": " << n << " registers differ";
        n_regs += n;
        if (n > 0) n_bad_rocs++;
        if (repair and pass < MAX_REPAIRS and n > 0) {
          roc.repair(diff);
          n_rewritten += n;
        }
      } catch (const pflib::Exception& e) {
        pflib_log(error) << "ROC " << i_roc << " not verified [" << e.name()
                         << "]: " << e.message();
        n_bad_rocs++;
      }
    }
    if (n_rewritten == 0) break;
    n_repaired += n_rewritten;
    pflib_log(info) << "rewrote " << n_rewritten
                    << " registers, comparing again";
  }
  std::string verdict =
      n_bad_rocs > 0 ? "FAIL" : (n_repaired > 0 ? "REPAIRED" : "OK");
  pflib_log(info) << "VERIFY_CONFIG " << verdict
                  << " rocs=" << pft->roc_ids().size()
                  << " bad_rocs=" << n_bad_rocs << " registers=" << n_regs
                  << " repaired=" << n_repaired;
  return n_bad_rocs == 0;
}

/// split a space separated list of file names
static std::vector<std::string> split_files(const std::string& list) {
  std::vector<std::string> files;
  std::istringstream ss{list};
  std::string f;
  while (ss >> f) files.push_back(f);
  return files;
}

static void roc(const std::string& cmd, Target* pft) {
  if (cmd == "VERIFY") {
    auto fname = pftool::readline("Calibration file (empty for none): ",
                                  pftool::state.calib_file);
    auto extra = split_files(pftool::readline(
        "Settings files applied after it (space separated, empty for none): ",
        ""));
    bool from_reset = pftool::readline_bool(
        "Hard reset before them (compare every register)? ", true);
    bool repair =
        pftool::readline_bool("Rewrite registers that differ? ", false);
    std::map<int, std::vector<Settings>> layers;
    if (not fname.empty()) layers = calib_layers(pft, fname);
    if (fname.empty() and extra.empty()) {
      pflib_log(warn) << "no calibration or settings files, nothing to compare";
    }
    for (int i_roc : pft->roc_ids()) {
      auto compiler = pflib::Compiler::get(pft->roc(i_roc).type());
      for (const auto& f : extra) {
        Settings s;
        compiler.extract(std::vector<std::string>{f}, s);
        layers[i_roc].push_back(s);
      }
    }
    verify_rocs(
        pft,
        [&](pflib::ROC& roc, int i_roc) {
          return roc.compareParameters(layers[i_roc], from_reset);
        },
        repair);
    return;
  }
  if (cmd == "SAVE_IMAGES") {
    auto prefix = pftool::readline_path("golden", "");
    for (int i_roc : pft->roc_ids()) {
      auto fname = prefix + "_roc" + std::to_string(i_roc) + ".ihex";
      pft->roc(i_roc).dumpSettings(fname, false, false);
      pflib_log(info) << "ROC " << i_roc << " image in " << fname;
    }
    return;
  }
  if (cmd == "VERIFY_IMAGE") {
    auto prefix = pftool::readline("Image prefix (<prefix>_rocN.ihex): ");
    bool repair =
        pftool::readline_bool("Rewrite registers that differ? ", false);
    verify_rocs(
        pft,
        [&](pflib::ROC& roc, int i_roc) {
          return roc.compareImage(prefix + "_roc" + std::to_string(i_roc) +
                                  ".ihex");
        },
        repair);
    return;
  }
  if (cmd == "APPLY_CALIB") {
    auto fname =
        pftool::readline("Calibration file: ", pftool::state.calib_file);
    apply_calib(pft, fname);
    return;
  }
  if (cmd == "HARDRESET") {
    pft->hardResetROCs();
  }
  if (cmd == "SOFTRESET") {
    pft->softResetROC();
  }
  if (cmd == "IROC") {
    pftool::state.iroc =
        pftool::readline_int("Which ROC to manage: ", pftool::state.iroc);
  }
  pflib::ROC roc = pft->roc(pftool::state.iroc);
  if (cmd == "RUNMODE_ALL") {
    for (int iroc : pft->roc_ids()) {
      pft->roc(iroc).setRunMode(true);
    }
  }
  if (cmd == "RUNMODE") {
    bool isRunMode = roc.isRunMode();
    isRunMode = pftool::readline_bool("Set ROC runmode: ", isRunMode);
    roc.setRunMode(isRunMode);
    pflib_log(debug) << "ROC " << pftool::state.iroc
                     << (isRunMode ? " set to RUNMODE"
                                   : " taken out of RUNMODE");
  }
  if (cmd == "STATUS") {
    for (const auto& i : pft->roc_ids()) {
      printf("ROC%d is %3s%s\n", i, (pft->roc(i).isRunMode() ? "ON" : "OFF"),
             (i == pftool::state.iroc ? " <- selected" : ""));
    }
  }
  if (cmd == "PAGE") {
    auto page = pftool::readline("Page? ", pftool::state.roc_page_names());
    auto params{roc.getParameters(page)};
    for (const auto& [name, val] : params) {
      std::cout << name << ": " << val << '\n';
    }
    std::cout << std::flush;
  }
  if (cmd == "PARAM_NAMES") {
    auto page = pftool::readline("Page? ", pftool::state.roc_page_names());
    for (const std::string& pn : pftool::state.roc_param_names(page)) {
      std::cout << pn << "\n";
    }
    std::cout << std::endl;
  }
  if (cmd == "POKE") {
    auto page = pftool::readline("Page: ", pftool::state.roc_page_names());
    auto param =
        pftool::readline("Parameter: ", pftool::state.roc_param_names(page));
    int val = pftool::readline_int("New value: ");
    roc.applyParameter(page, param, val);
  }
  if (cmd == "LOAD") {
    std::cout << "\n"
                 " --- This command expects a YAML file with page names, "
                 "parameter names and their values.\n"
              << std::flush;
    std::string fname = pftool::readline("Filename: ");
    bool prepend_defaults = pftool::readline_bool(
        "Update all parameter values on the chip using the defaults in the "
        "manual for any values not provided? ",
        false);
    if (pft->nrocs() > 1) {
      bool apply_to_all = pftool::readline_bool(
          "Apply this same file to all the ROCs (Y) or just to the selected "
          "i_roc = " +
              std::to_string(pftool::state.iroc) + "? ",
          false);
      if (apply_to_all) {
        for (int iroc : pft->roc_ids()) {
          // TODO
          // if we are reasonably confident that all ROCs in a target will have
          // the same type_version, we could speed this up by compiling the file
          // to registers _once_ and then using ROC::setRegisters
          pft->roc(iroc).loadParameters(fname, prepend_defaults);
        }
      } else {
        roc.loadParameters(fname, prepend_defaults);
      }
    } else {
      // don't bother asking if apply-to-all or only selected
      // since they are the same when there is only one ROC
      roc.loadParameters(fname, prepend_defaults);
    }
  }
  if (cmd == "DUMP") {
    std::string fname = pftool::readline_path(
        "hgcroc_" + std::to_string(pftool::state.iroc) + "_settings", ".yaml");
    roc.dumpSettings(fname, true, true);
  }
  if (cmd == "DUMP_IMAGE") {
    std::string fname = pftool::readline_path(
        "hgcroc_" + std::to_string(pftool::state.iroc) + "_settings", ".ihex");
    roc.dumpSettings(fname, false, false);
  }
}

namespace {
auto menu_roc =
    pftool::menu("ROC", "Read-Out Chip Configuration", roc_render)
        ->line("STATUS", "Show the ROC status", roc)
        ->line("HARDRESET", "Hard reset to all rocs", roc)
        ->line("SOFTRESET", "Soft reset to all rocs", roc)
        ->line("IROC", "Change the active ROC number", roc)
        ->line("RUNMODE", "set/clear the run mode", roc)
        ->line("RUNMODE_ALL", "put all the ROCs into run mode", roc)
        ->line("PAGE", "a page of the parameters on the chip", roc)
        ->line("PARAM_NAMES", "Print a list of parameters on a page", roc)
        ->line("POKE", "change a single parameter value", roc)
        ->line("LOAD", "Load parameter values onto the chip from a YAML file",
               roc)
        ->line("APPLY_CALIB",
               "Load the target's calibration set (base, per ROC, masks)", roc)
        ->line("VERIFY",
               "compare all ROCs with the calibration set and settings files",
               roc)
        ->line("SAVE_IMAGES", "dump all ROCs to <prefix>_rocN.ihex", roc)
        ->line("VERIFY_IMAGE", "compare all ROCs with <prefix>_rocN.ihex", roc)
        ->line("DUMP_IMAGE", "dump hgcroc settings to an image", roc)
        ->line("DUMP", "Dump hgcroc settings to a file", roc);

auto menu_roc_expert =
    menu_roc
        ->submenu("EXPERT", "expert interaction with ROC", roc_expert_render)
        ->line("PAGE", "view a page of register values", roc_expert)
        ->line("POKE", "change a single register's value", roc_expert)
        ->line("LOAD", "load many register values from a CSV or IHEX",
               roc_expert)
        ->line("DUMP", "write out all the register values into a CSV or IHEX",
               roc_expert)
        ->line("DIRECT_ACCESS_PARAMETERS",
               "print out the names of the direct access parameters",
               roc_expert)
        ->line("GET_DIRECT_ACCESS",
               "print out values of direct access parameters", roc_expert)
        ->line("SET_DIRECT_ACCESS", "set direct access parameter bits",
               roc_expert);
}  // namespace
