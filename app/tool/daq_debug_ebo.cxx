#include "daq_debug_ebo.h"
#include "daq_run.h"

void daq_debug_ebo(Target* tgt) {
  int nevents = pftool::readline_int("How many events? ", 100);
  pftool::state.daq_rate =
      pftool::readline_int("Readout rate? (Hz) ", pftool::state.daq_rate);

  std::string fname = pftool::readline_path("checkebo", ".csv");
  const auto& mapping = tgt->getRocErxMapping();
  DecodeAndWriteToCSV checker(
    fname,
    [](std::ofstream& f) {
      f << "sample,roc,half,event,bx,orbit\n";
    },
    [&mapping](std::ofstream& f,
       const pflib::packing::MultiSampleECONDEventPacket& ep) {
      for (int i_sample{0}; i_sample < ep.samples.size(); i_sample++) {
        for (int i_erx{0}; i_erx < ep.samples.at(i_sample).links.size(); i_erx++) {
          auto [roc, half] = mapping.toROCHalf(i_erx);
          const auto& link{ep.samples[i_sample].links[i_erx]};
          f << i_sample << ','
            << roc << ','
            << half << ','
            << link.event << ','
            << link.bx << ','
            << link.orbit << '\n';
        }
      }
    },
    tgt->nrocs()*2
  );
  tgt->setup_run(1, pftool::state.daq_format_mode, pftool::state.daq_contrib_id);
  daq_run(tgt, "PEDESTAL", checker, nevents, pftool::state.daq_rate);
}
