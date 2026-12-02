import numpy as np
import matplotlib.pyplot as plt
import pandas as pd
from pathlib import Path
import argparse
import json

parser = argparse.ArgumentParser()
parser.add_argument('dataset', type=Path, help='LED bias scan file path')
plot_type = ['MEAN', 'RAW', 'HEATMAP']
parser.add_argument('-pt', '--plot_type', choices=plot_type, default=plot_type[0], type=str, help=f'Plotting type. Options: {", ".join(plot_type)}')
args = parser.parse_args()

data_dir = args.dataset.parent
output_dir = data_dir / f"{args.dataset.stem}_LED_pulses"
output_dir.mkdir(exist_ok = True)

with open(args.dataset, 'r') as f:
    header = json.loads(f.readline().lstrip('# '))

roc_number = header.get("ROC number", "Unknown") #added Unknown because in older files, the ROC number is not stored in the header

df = pd.read_csv(args.dataset, comment='#', skipinitialspace=True)

for channel, ch_df in df.groupby('ch'): #group by channel

    for role, role_df in ch_df.groupby('cmb_role'): # group by flashing or recording CMB

        for dacSiPM, sipm_df in role_df.groupby('dacSiPM'): #group by SiPM

            if role == "flash":
                led_col = "dacLED" #the applied LED DAC on the CMB that was flashed
                title = " LEDs flashed on this CMB"
            else:
                led_col = "flash_dacLED" #the LED DAC value that was applied on the CMB that flashed
                title = "LEDs flashed on other CMB"

            if args.plot_type == 'MEAN':

                mean = sipm_df.groupby([led_col, 'time'], as_index=False).agg(adc=('adc', 'mean')).sort_values([led_col, 'time']) # compute mean over multiple events

                cmap = plt.get_cmap('viridis')
                led_groups = mean.groupby(led_col)
                n = len(led_groups)

                fig_mean, ax_mean = plt.subplots(figsize=(8, 5))

                for i, (dacLED, mean_df) in enumerate(led_groups):

                    color = cmap(i / max(n - 1, 1))
                    ax_mean.scatter(mean_df['time'], mean_df['adc'], marker='o', s=10, linewidth=1, color=color, label=f'LED DAC {dacLED}')

                ax_mean.set_xlabel('Time [ns]', size=13)
                ax_mean.set_ylabel('Mean ADC', size=13)
                ax_mean.set_title(f'ROC {roc_number}, CH {channel}, SiPM DAC {dacSiPM}, {title}', size=13)
                ax_mean.grid(True)
                ax_mean.legend(bbox_to_anchor=(0.9, 1), loc='upper left', fontsize=9)
                plt.tight_layout()

                output_name = (f'ROC_{roc_number}_CH_{channel}_sipmDAC_{dacSiPM}_{role}_ADCmean.png')
                plt.savefig(output_dir / output_name, dpi=300)
                plt.close(fig_mean)

            elif args.plot_type == 'RAW':

                n_events = sipm_df.groupby('time').size()

                cmap = plt.get_cmap('viridis')
                led_groups = sipm_df.groupby(led_col)
                n = len(led_groups)

                fig_raw, ax_raw = plt.subplots(figsize=(8, 5))

                for i, (dacLED, raw_df) in enumerate(led_groups):

                    color = cmap(i / max(n - 1, 1))
                    ax_raw.scatter(raw_df['time'], raw_df['adc'], marker='o', s=10, linewidth=1, color=color, label=f'LED DAC {dacLED}')

                ax_raw.set_xlabel('Time [ns]', size=13)
                ax_raw.set_ylabel('ADC', size=13)
                ax_raw.set_title(f'Raw distribution, ROC {roc_number}, CH {channel}, SiPM DAC {dacSiPM}\n {title}', size=13)
                ax_raw.grid(True)
                ax_raw.legend(bbox_to_anchor=(0.9, 1), loc='upper left', fontsize=9)
                plt.tight_layout()

                output_name = (f'ROC_{roc_number}_CH_{channel}_sipmDAC_{dacSiPM}_{role}_ADCraw.png')
                plt.savefig(output_dir / output_name, dpi=300)
                plt.close(fig_raw)

            elif args.plot_type == 'HEATMAP':

                led_groups = sipm_df.groupby(led_col)

                for dacLED, group_df in led_groups:

                    n_events = group_df.groupby('time').size()

                    times = np.sort(group_df['time'].unique())

                    y_bins = 128 #1024/8 = 128 for 1024 ADC bins
                    y_edges = np.linspace(0, 1024, y_bins + 1)

                    mp = (times[:-1] + times[1:])/2 #midpoint between middle of timebins = actual timepoints
                    x_edges = np.concatenate(([times[0] - (mp[0]-times[0])], mp, [times[-1] + (times[-1] - mp[-1])]))

                    H,_,_ = np.histogram2d(group_df['time'], group_df['adc'], bins=[x_edges, y_edges])

                    #normalize each column (i.e. ADC axis for each time slice)
                    H_norm = np.zeros_like(H)
                    row_max = H.max(axis=1, keepdims=True) #max count per timeslice
                    nonzero_mask = row_max[:,0] != 0 #to handle division by zero
                    H_norm[nonzero_mask, :] = H[nonzero_mask, :] / row_max[nonzero_mask, :]


                    fig_heat, ax_heat = plt.subplots(figsize=(8, 5))
                    im = ax_heat.imshow(
                        H_norm.T,
                        extent=[x_edges[0], x_edges[-1], y_edges[0], y_edges[-1]],
                        origin='lower',
                        aspect='auto',
                        cmap='inferno',
                        vmin=0,
                        vmax=1
                    )

                    cb = fig_heat.colorbar(im, ax=ax_heat)
                    cb.set_label(label='Relative counts (normalized per timepoint)', size=12)
                    ax_heat.set_xlabel('Time [ns]', size=13)
                    ax_heat.set_ylabel(f'ADC, #bins = {y_bins}', size=13)
                    ax_heat.set_title(f'ROC {roc_number}, CH {channel}, SiPM DAC {dacSiPM}, LED DAC {dacLED}, Events per timepoint: {n_events.min()}-{n_events.max()}\n {title}', size=13)
                    plt.tight_layout()

                    output_name = (f'ROC_{roc_number}_CH_{channel}_sipmDAC_{dacSiPM}_LED_DAC_{dacLED}_{role}_ADCheatmap.png')
                    plt.savefig(output_dir / output_name, dpi=300)
                    plt.close(fig_heat)






