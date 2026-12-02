/* Copyright (C)
* 2015 - John Melton, G0ORX/N6LYT
* 2025 - Christoph van Wüllen, DL1YCF
*
*   This program is free software: you can redistribute it and/or modify
*   it under the terms of the GNU General Public License as published by
*   the Free Software Foundation, either version 3 of the License, or
*   (at your option) any later version.
*
*   This program is distributed in the hope that it will be useful,
*   but WITHOUT ANY WARRANTY; without even the implied warranty of
*   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
*   GNU General Public License for more details.
*
*   You should have received a copy of the GNU General Public License
*   along with this program.  If not, see <https://www.gnu.org/licenses/>.
*
*/

#ifndef _RADIO_H_
#define _RADIO_H_

#include "adc.h"
#include "discovered.h"
#include "receiver.h"
#include "transmitter.h"

enum _pa_power_enum {
  PA_1W = 0,
  PA_5W,
  PA_10W,
  PA_30W,
  PA_50W,
  PA_100W,
  PA_200W,
  PA_500W,
  PA_1KW
};

//
// BOOLEAN conversion macros
//
// SET    converts an int to a boolean (the result is 0 or 1)
// NOT    converts an int to a boolean and inverts it
// TOGGLE has an l-value as argument and inverts it,
//        TOGGLE(a) is equivalent to a = NOT(a)

#define SET(a) (a) ? 1 : 0
#define NOT(a) (a) ? 0 : 1
#define TOGGLE(a) a = (a) ? 0 : 1

extern DISCOVERED *radio;
extern int radio_is_remote;

extern GtkWidget *fixed;

enum _filter_board_enum {
  NO_FILTER_BOARD = 0,
  ALEX,
  APOLLO,
  CHARLY25,
  N2ADR
};

enum _region_enum {
  REGION_OTHER = 0,
  REGION_UK,
  REGION_WRC15  // 60m band allocation for countries implementing WRC15
};

enum _capture_state {
  CAP_INIT = 0,            // util first recording
  CAP_RECORDING,           // audio is being recorded
  CAP_RECORD_DONE,         // record buffer full
  CAP_AVAIL,               // audio recording finished
  CAP_XMIT,                // captured audio is being transmitted
  CAP_XMIT_DONE,           // captured audio data transmission ended
  CAP_REPLAY,              // captured audio is replayed locally
  CAP_REPLAY_DONE,         // captured audio replay ended
  CAP_GOTOSLEEP,           // hide capture state display
  CAP_SLEEPING             // capture state is hidden
};

//
// WDSP-independent constants used for display, detector and alc modes
// We start at 100 so no confusion with values from "old" props files
//
enum _display_enum {
  DISP_SMETER_PEAK     = 100,
  DISP_SMETER_AVERAGE,
  DISP_ALC_PEAK,
  DISP_ALC_AVERAGE,
  DISP_ALC_GAIN,  // no longer used but kept to stabilise enum valus
  DISP_DET_PEAK,
  DISP_DET_AVERAGE,
  DISP_DET_ROSENFELL,
  DISP_DET_SAMPLEHOLD,
  DISP_AVG_NONE,
  DISP_AVG_RECURSIVE,
  DISP_AVG_LOGRECURSIVE,
  DISP_AVG_TIMEWINDOW
};

// RX and TX frequency calibration (relative, in Hz per 10 MHz)
extern int frequency_calibration;
extern int region;

static inline long long calibrated_frequency(long long f) {
  //
  // Assuming long long is 64 bit and can hold number up to 2^63,
  // the following does not overflow for frequencies up to 750 GHz.
  //
  return (f * (10000000LL + frequency_calibration)) / 10000000LL;
}

extern int RECEIVERS;
extern int PS_TX_FEEDBACK;
extern int PS_RX_FEEDBACK;

extern RECEIVER *receiver[];
extern RECEIVER *active_receiver;

extern TRANSMITTER *transmitter;

enum _cw_keyer_mode_enum {
  KEYER_STRAIGHT = 0,
  KEYER_MODE_A,
  KEYER_MODE_B
};

enum _mic_input_xlr_enum {
  MIC3P55MM = 0,
  MICXLR
};

enum _sat_mode_enum {
  SAT_NONE,
  SAT_MODE,
  RSAT_MODE
};

extern int sat_mode;

extern int soapy_radio_sample_rate;
extern int soapy_iqswap;

extern int atlas_penelope;
extern int atlas_clock_source_10mhz;
extern int atlas_clock_source_128mhz;
extern int atlas_mic_source;
extern int atlas_janus;

extern int tx_out_of_band_allowed;

extern int filter_board;
extern int pa_enabled;
extern int pa_power;
extern double pa_trim[11];
extern const int pa_power_list[];

extern int slider_rows;
extern int toolbar_rows;

extern int mic_linein;
extern double linein_gain;
extern int mic_boost;
extern int orion_mic_bias_enabled;
extern int orion_mic_ptt_enabled;
extern int orion_mic_ptt_tip;
extern int g2_mic_input_xlr;

extern int receivers;

extern ADC adc[3];

extern int locked;

extern int duplex;
extern int mute_rx_while_transmitting;
extern int rx_height;

extern int cw_keys_reversed;
extern int cw_keyer_speed;
extern int cw_keyer_mode;
extern int cw_keyer_weight;
extern int cw_keyer_spacing;
extern int cw_keyer_internal;
extern int cw_keyer_sidetone_volume;
extern int cw_keyer_ptt_delay;
extern int cw_keyer_hang_time;
extern int cw_keyer_sidetone_frequency;
extern int cw_breakin;
extern int cw_ramp_width;

extern int enable_auto_tune;
extern int auto_tune_flag;
extern int auto_tune_end;

extern int enable_tx_inhibit;
extern int TxInhibit;

extern int vfo_encoder_divisor;
extern int vfo_snap;
extern int pan_vertical_drag_enable;

extern int protocol;
extern int device;
extern int new_pa_board;
extern int ptt;
extern int ptt_delay;
extern int mox;
extern int memory_tune;
extern int full_tune;

extern int tx_fifo_underrun;
extern int tx_fifo_overrun;
extern int high_swr_seen;
extern int sequence_errors;

extern unsigned int exciter_power;
extern unsigned int alex_forward_power; // Avg
extern unsigned int alex_forward_max;   // PEP
extern unsigned int alex_reverse_power;
extern unsigned int ADC1;
extern unsigned int ADC0;

extern int split;

extern unsigned char OCtune;
extern int OCfull_tune_time;
extern int OCmemory_tune_time;
extern long long tune_timeout;

extern int meter_type;
extern int extended_meter;

//extern int vox;
extern int CAT_cw_is_active;
extern int MIDI_cw_is_active;
extern int hpsdr_ptt;
extern int cw_key_hit;
extern int n_adc;

//
// div_auto_mode
//
// The order is the order of the objective list in the Diversity menu, whose
// rows are these values. The value is what is written to the props file and
// sent to a client, so a new objective goes on the end.
//
enum {
  DIV_MANUAL = 0,     // manual gain/phase only
  DIV_AUTO_SUM,       // co-phase the two antennas (maximum ratio combining)
  DIV_AUTO_NULL,      // minimise the correlated component (noise cancelling)
  DIV_AUTO_BEST       // use whichever antenna has the better SNR
};

extern int diversity_enabled;
extern int div_auto_mode;
extern double auto_div_cos, auto_div_sin;
extern double div_norm;         // output-level normaliser, 1.0 when off
extern double man_div_cos, man_div_sin;
extern double man_div_gain, man_div_phase;
extern double auto_div_gain, auto_div_phase;

extern int capture_state;
extern const int capture_max;
extern int capture_record_pointer;
extern int capture_replay_pointer;
extern double *capture_data;

extern int have_rx_gain;               // programmable RX gain available
extern int have_rx_att;                // step attenuator available -31 ... 0 dB
extern int have_preamp;                // switchable preamp
extern int have_dither;                // Dither bit can be used
extern int have_alex_att;              // ALEX board does have 0/10/20/30 dB attenuator
extern int have_saturn_xdma;           // Running inside a G2 *and* using XDMA interface
extern int have_g2v1;                  // Running inside a G2V1
extern int have_g2v2;                  // Running inside a G2V2
extern int have_lime;                  // The radio is a LIME-SDR
extern int have_pluto;                 // The radio is an Adalm Pluto
extern int have_radioberry1;           // RadioBerry with first-generation  firmware
extern int have_radioberry2;           // RadioBerry with second-generation firmware
extern int have_radioberry3;           // RadioBerry with third-generation firmware (pio support)
extern int rx_gain_calibration;        // used to calibrate the input signal

extern double drive_min;               // minimum value of the drive slider
extern double drive_max;               // maximum value of the drive slider
extern double drive_digi_max;          // maximum value allowed in DIGU/DIGL

extern int display_warnings;
extern int display_pacurr;

extern int hl2_audio_codec;
extern int hl2_cl1_input;
extern int hl2_ah4_atu;

extern int anan10E;

extern int mute_spkr_amp;              // Mute audio amplifier in radio    (ANAN-7000, G2)
extern int mute_spkr_xmit;             // Mute audio amplifier in radio upon transmitting (ANAN-7000, G2)

extern int VFO_WIDTH;                  // Width allocated to VFO bar
extern int VFO_HEIGHT;                 // VFO bar height
extern int METER_WIDTH;                // Width allocated to the meter
extern int ADD_METER_WIDTH;            // Wdith allocated to extended part of meter (included in METER_WIDTH)
extern const int MENU_WIDTH;           // Width of the Menu and Hide/Show buttons

extern int rx_stack_horizontal;
extern int suppress_popup_sliders;
extern const int tx_dialog_width;
extern const int tx_dialog_height;

//
// All global functions declared here start with "radio_",
// exception: GTK extensions such as my_combo_attach(), my_scroll_cb(),
//            my_range_get_value_as_int()
//
extern gboolean radio_keypress_cb(GtkWidget *widget, GdkEventKey *event, gpointer data);
extern void   radio_n2adr_oc_settings(void);
extern void   radio_load_filters(int fb);
extern void   radio_set_voxenable(int state);
extern void   radio_set_voxlevel(double level);
extern void   radio_set_ptt_delay(int delay);
extern void   radio_set_mox(int state);
extern void   radio_toggle_mox(void);
extern void   radio_toggle_tune(void);
extern void   radio_save_state(void);
extern void   radio_shutdown(void);
extern void   radio_reboot(void);
extern void   radio_exit_program(void);
extern void   radio_stop_radio(void);
extern void   radio_iconify(void);
extern void   radio_reconfigure(void);
extern void   radio_reconfigure_screen(void);
extern void   radio_stop_program(void);
extern void   radio_start_radio(void);
extern void   radio_change_receivers(int r);
extern void   radio_change_sample_rate(int rate);
extern void   radio_apply_band_settings(int flag, int id);
extern void   radio_tx_vfo_changed(void);
extern void   radio_split_toggle(void);
extern void   radio_set_split(int v);
extern void   radio_set_mox(int state);
extern void   radio_set_twotone(TRANSMITTER *tx, int state);
extern void   radio_set_tune(int state);
extern void   radio_set_txnoise(TRANSMITTER *tx, int state);
extern void   radio_set_duplex(int state);
extern void   radio_set_cw_speed(int s);
extern void   radio_set_sidetone_freq(int f);
extern void   radio_set_vox(int state);
extern double radio_get_drive(void);
extern void   radio_set_drive(double d);
extern void   radio_set_diversity(int state);
extern void   radio_set_diversity_gain(double g);
extern void   radio_set_diversity_phase(double p);
extern void   radio_calc_drive_level(int tune);
extern void   radio_calc_div_params(void);
extern void   radio_calc_tune_drive_level(void);
extern void   radio_set_panhigh(int id, int value);
extern void   radio_set_panlow(int id, int value);
extern void   radio_set_panstep(int id, int value);
extern void   radio_set_attenuation(int id, int value);
extern void   radio_set_adc_attenuation(int a, int value);
extern void   radio_set_random(int id, int value);
extern void   radio_set_dither(int id, int value);
extern void   radio_set_preamp(int id, int value);
extern void   radio_toggle_preamp(int id);
extern void   radio_set_c25_att(int id, int value);
extern void   radio_set_alex_attenuation(int v);
extern void   radio_set_satmode(int mode);
extern int    radio_max_band(void);
extern void   radio_start_xmit_captured_data(void);
extern void   radio_end_xmit_captured_data(void);
extern void   radio_start_capture(void);
extern void   radio_end_capture(void);
extern void   radio_protocol_run(void);
extern void   radio_protocol_stop(void);
extern void   radio_protocol_restart(void);
extern void   radio_start_auto_tune(void);
extern void   radio_set_anan10E(int new);
extern void   radio_set_squelch_enable(int id, int enable);
extern void   radio_set_squelch(int id, double value);
extern void   radio_set_agc_gain(int id, double value);
extern void   radio_set_af_gain(int id, double value);
extern void   radio_set_rf_gain(int id, double value);
extern void   radio_set_mic_gain(double value);
extern void   radio_set_linein_gain(double value);
extern void   radio_set_zoom(int id, int value);
extern void   radio_set_pan(int id, int value);

extern int compare_doubles(const void *a, const void *b);

extern int  radio_client_change_receivers(gpointer data);
extern int  radio_client_start(gpointer data);
extern int  radio_client_set_mox(gpointer data);
extern int  radio_client_set_vox(gpointer data);
extern int  radio_client_set_tune(gpointer data);
extern int  radio_client_set_twotone(gpointer data);
extern int  radio_client_set_txnoise(gpointer data);
extern int  radio_server_protocol_run(gpointer data);
extern int  radio_server_protocol_stop(gpointer data);

extern int optimize_for_touchscreen;
extern int smeter3dB;

//
// GTK extensions
//
extern void my_combo_attach(GtkGrid *grid, GtkWidget *combo, int row, int col, int spanrow, int spancol);
extern gboolean my_scroll_cb(GtkWidget *w, GdkEventScroll *ev, gpointer data);
extern int my_range_get_value_as_int(GtkRange *w);

//
// MOX state
//
static inline int radio_is_transmitting() { return mox; }
//
// Macro to flag an unimplemented client/server feature,
// or a client trying to do things only a server should do.
//
// This results in a fatal error with a dialog box
//
#define ASSERT_SERVER(ret)                                                    \
    if (radio_is_remote) {                                                    \
      char *msg = g_new(char, 512);                                           \
      snprintf(msg, 512, "WARNING %s:\nClient/Server Not Implemented!", __func__); \
      g_idle_add(fatal_error, msg);                                           \
      return ret;                                                             \
   }

#endif
