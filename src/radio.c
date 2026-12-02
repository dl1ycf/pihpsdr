/* Copyright (C)
*  2015 - John Melton, G0ORX/N6LYT
*  2025 - Christoph van Wüllen, DL1YCF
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

#include <gtk/gtk.h>
#include <math.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <termios.h>

#include "actions.h"
#include "adc.h"
#include "agc.h"
#include "appearance.h"
#include "audio.h"
#include "band.h"
#include "channel.h"
#include "client_server.h"
#include "css.h"
#include "discovered.h"
#include "diversity_auto.h"
#include "dxcluster.h"
#include "ext.h"
#include "filter.h"
#include "g2panel.h"
#include "gpio.h"
#include "iambic.h"
#include "main.h"
#include "meter.h"
#include "message.h"
#ifdef MIDI
  #include "midi.h"
#endif
#include "mode.h"
#include "mox_button.h"
#include "new_menu.h"
#include "new_protocol.h"
#include "old_protocol.h"
#include "profiles.h"
#include "property.h"
#include "radio.h"
#include "receiver.h"
#include "rigctl.h"
#include "rx_panadapter.h"
#include "server_menu.h"
#include "sliders.h"
#ifdef TCI
  #include "tci.h"
#endif
#include "test_menu.h"
#include "theme.h"
#include "toolbar.h"
#include "transmitter.h"
#include "tts.h"
#include "tx_panadapter.h"
#include "saturnmain.h"
#ifdef SOAPYSDR
  #include "soapy_protocol.h"
#endif
#include "store.h"
#include "vfo.h"
#include "waterfall.h"

#define min(x,y) (x<y?x:y)
#define max(x,y) (x<y?y:x)

const int MENU_WIDTH = 60;

int METER_WIDTH = 160;            // re-calculated for the current VFO bar layout
int ADD_METER_WIDTH = 50;         // re-calculated for the current VFO bar layout

int VFO_HEIGHT = 80;              // taken from the current VFO bar layout
int VFO_WIDTH = 530;              // taken from the current VFO bar layout

static int SLIDERS_HEIGHT = 50;   // dynamically adjusted to the display height
static int TOOLBAR_HEIGHT = 30;   // dynamically adjusted to the display height

int rx_stack_horizontal = 0;
int suppress_popup_sliders = 0;

GtkWidget *fixed;
static GtkWidget *hide_b;
static GtkWidget *menu_b;
static GtkWidget *vfo_panel;
static GtkWidget *meter;

// RX and TX frequency calibration (relative, in Hz per 10 MHz)
int frequency_calibration = 0;

int sat_mode = SAT_NONE;

int region = REGION_OTHER;

int soapy_radio_sample_rate;   // alias for radio->soapy.sample_rate
int soapy_iqswap = 1;

DISCOVERED *radio = NULL;
int radio_is_remote = FALSE;

static char property_path[128];
static GMutex property_mutex;

RECEIVER *receiver[8];
RECEIVER *active_receiver;
TRANSMITTER *transmitter = NULL;

int RECEIVERS;
int PS_TX_FEEDBACK;
int PS_RX_FEEDBACK;

int atlas_penelope = 0; // 0: no TX, 1: Penelope TX, 2: PennyLane TX
int atlas_clock_source_10mhz = 0;
int atlas_clock_source_128mhz = 0;
int atlas_mic_source = 0;
int atlas_janus = 0;

//
// if hl2_audio_codec is set,  audio data is included in the HPSDR
// data stream and the "dither" bit is set. This is used by a
// "compagnion board" and  a variant of the HL2 firmware
// This bit can be set in the "RADIO" menu.
//
// if hl2_cl1_input is set, CL1 is used as a master clock input
// for a 10 MHz reference clock, and CL2 is used as a 10 MHz
// reference output.
//
// if hl2_ah4_atu is set, then the TUNE-ing state is indicated in
// the protocol such that the HL2 looks for an Icom AH4 tuner and
// starts a TUNE sequence. If this variable is set but not AH4 tuner
// is connected, then RF will be temporarily removed at the beginning
// of TUNE-ing which may cause problems (e.g. if using another tuner
// type controlled by the Hl2 IO-Board).
// On the other hand, the "tuner" register of the IO-Board will only
// be written to if hl2_ah4_atu is *not* set.
//

int hl2_audio_codec = 0;
int hl2_cl1_input = 0;
int hl2_ah4_atu = 0;

//
// if anan10E is set, we have a limited-capacity HERMES board
// with 2 RX channels max, and the PureSignal TX DAC feedback
// is hard-coded to RX2, while for the PureSignal RX feedback
// one must use RX1. This is the case for Anan-10E and Anan-100B
// radios.
//
int anan10E = 0;

int mute_spkr_amp = 0;      // Mute audio amplifier in radio                (ANAN-7000, G2)
int mute_spkr_xmit = 0;     // Mute audio amplifier in radio upon transmit  (ANAN-7000, G2)

static int radio_protocol_running = 0;

int tx_out_of_band_allowed = 0;

int filter_board = ALEX;
int pa_enabled = 1;
int pa_power = PA_1W;
const int pa_power_list[] = {1, 5, 10, 30, 50, 100, 200, 500, 1000};
double pa_trim[11];

int slider_rows = 2;
int toolbar_rows = 2;

int mic_linein = 0;        // Use microphone rather than linein in radio's audio codec
double linein_gain = 0.0;  // -34.0 ... +12.5 in steps of 1.5 dB
int mic_boost = 0;
int orion_mic_bias_enabled = 0;
int orion_mic_ptt_enabled = 0;
int orion_mic_ptt_tip = 0;
int g2_mic_input_xlr = 0;

int receivers;

ADC adc[3];    // adc[2] contains the PS RX feedback antenna nothing else

int locked = 0;

int cw_keys_reversed = 0;              // 0=disabled 1=enabled
int cw_keyer_speed = 16;               // 1-60 WPM
int cw_keyer_mode = KEYER_MODE_A;      // Modes A/B and STRAIGHT
int cw_keyer_weight = 50;              // 0-100
int cw_keyer_spacing = 0;              // 0=on 1=off
int cw_keyer_internal = 1;             // 0=external 1=internal
int cw_keyer_sidetone_volume = 50;     // 0-127
int cw_keyer_ptt_delay = 30;           // 0-255ms
int cw_keyer_hang_time = 500;          // ms
int cw_keyer_sidetone_frequency = 800; // Hz
int cw_breakin = 1;                    // 0=disabled 1=enabled
int cw_ramp_width = 9;                 // default value (in ms)

int enable_auto_tune = 0;
int auto_tune_flag = 0;
int auto_tune_end = 0;

int enable_tx_inhibit = 0;
int TxInhibit = 0;

int vfo_encoder_divisor = 1;
int vfo_snap = 0;
int pan_vertical_drag_enable = 1;

int protocol;
int device;
int new_pa_board = 1; // Indicates Rev.24 PA board for HERMES/ANGELIA/ORION

int tx_fifo_underrun = 0;
int tx_fifo_overrun = 0;
int sequence_errors = 0;
int high_swr_seen = 0;

//
// "slow ADC" readings:
// e.g. used for exciter/forware/reverse power,
// and for PA voltage/current/temperature,
// depending on the radio model
//
unsigned int exciter_power = 0;
unsigned int alex_forward_max = 0;
unsigned int alex_forward_power = 0;
unsigned int alex_reverse_power = 0;
unsigned int ADC1 = 0;
unsigned int ADC0 = 0;

int ptt = 0;
int ptt_delay = 0;
int mox = 0;
int have_rx_gain = 0;                  // RF frontend has RF gain steps
int have_rx_att = 0;                   // RF frontend has step attenuator
int have_alex_att = 0;                 // RF frontend has ALEX (switched) attenuator
int have_preamp = 0;                   // RF frontend has switchable preamp
int have_dither = 0;                   // RF ADC has a "dither" bit
int have_saturn_xdma = 0;              // We are running on a G2 *and* the radio is via XDMA
int have_g2v1 = 0;                     // We are running on a G2V1
int have_g2v2 = 0;                     // We are running on a G2V2
int have_lime = 0;                     // We are running a LimeSDR
int have_pluto = 0;                    // We are running an AdalmPluto
int have_radioberry1 = 0;              // We are running a RadioBerry V1
int have_radioberry2 = 0;              // We are running a RadioBerry V2
int have_radioberry3 = 0;              // We are running a RadioBerry V3
int rx_gain_calibration = 0;           // RF gain set to this value when "no attenuation"

int split = 0;

int memory_tune = 0;
int full_tune = 0;
unsigned char OCtune = 0;     // Mask to be ORed with OC outputs during Ftune/Mtune
int OCfull_tune_time = 3000;  // ms
int OCmemory_tune_time = 500; // ms
long long tune_timeout;

int meter_type = 1;
int extended_meter = 1;

int CAT_cw_is_active = 0;
int MIDI_cw_is_active = 0;
int hpsdr_ptt = 0;  // PTT line *from* radio (only P1 and P2)
int cw_key_hit = 0;
int n_adc = 1;

int diversity_enabled = 0;
int div_auto_mode = DIV_MANUAL;

// Parameters for "manual" diversity
double man_div_cos = 1.0;       // I factor for diversity
double man_div_sin = 0.0;       // Q factor for diversity
double man_div_gain = 0.0;      // gain for diversity (in dB)
double man_div_phase = 0.0;    // phase for diversity (in degrees, 0 ... 360)

//parameters for "auto" diversity
double auto_div_gain = 0.0;
double auto_div_phase = 0.0;
double auto_div_cos = 1.0;
double auto_div_sin = 0.0;
//
// Scales the combined output so it stays at the level of arm 0 alone. 1.0
// unless the auto-diversity engine sets it - see div_norm_refresh() in
// diversity_auto.c.
//
double div_norm = 1.0;
//

// Audio capture and replay
// (Equalisers are switched off during capture and replay)
//
int capture_state = CAP_INIT;
const int capture_max = 960000;  // 20 seconds
int capture_record_pointer;
int capture_replay_pointer;
double *capture_data = NULL;

int optimize_for_touchscreen = 0;
int smeter3dB = 0;  // if set, S meter steps are 3dB instead of 6 dB

int duplex = FALSE;
int mute_rx_while_transmitting = FALSE;

double drive_min = 0.0;
double drive_max = 100.0;
double drive_digi_max = 100.0; // maximum drive in DIGU/DIGL

int display_warnings = TRUE;
int display_pacurr = TRUE;

gint window_x_pos = 0;
gint window_y_pos = 0;

int rx_height;

const int tx_dialog_width = 240;
const int tx_dialog_height = 400;

typedef struct {
  char *port;
  speed_t speed;
  int baud_as_integer;
} SaturnSerialPort;

static SaturnSerialPort SaturnSerialPortsList[] = {
  {"/dev/serial/by-id/g2-front-9600", B9600, 9600},
  {"/dev/serial/by-id/g2-front-115200", B115200, 115200},
  {"/dev/ttyAMA1", B9600, 9600},
  {"/dev/ttyS3", B9600, 9600},
  {"/dev/ttyS7", B115200, 115200},
  {NULL, 0, 0}
};

static void radio_restore_state(void);

//
// This is the key-press handler which is activated as soon as the
// radio is running
//
// cppcheck-suppress constParameterCallback
gboolean radio_keypress_cb(GtkWidget *widget, GdkEventKey *event, gpointer data) {
  gboolean ret = TRUE;
  //
  // Intercept key-strokes. The "keypad" stuff
  // has been contributed by Ron.
  // Everything that is not intercepted is handled downstream.
  //
  // space             ==>  MOX
  // d                 ==>  active  receiver VFO one step down
  // D                 ==>  "other" receiver VFO ten steps down
  // I                 ==>  "iconify" window
  // m,M               ==>  open main menu
  // u                 ==>  active  receiver VFO one step up
  // U                 ==>  "other" receiver VFO one step up
  //
  // Keypad 0..9       ==>  NUMPAD 0 ... 9
  // Keypad Decimal    ==>  NUMPAD DEC
  // Keypad Subtract   ==>  NUMPAD BS
  // Keypad Divide     ==>  NUMPAD CL
  // Keypad Multiply   ==>  NUMPAD Hz
  // Keypad Add        ==>  NUMPAD kHz
  // Keypad Enter      ==>  NUMPAD MHz
  //
  // Function keys invoke Text-to-Speech machine
  // (see tts.c)
  // F1                ==>  Frequency
  // F2                ==>  Mode
  // F3                ==>  Filter width
  // F4                ==>  RX S-meter level
  // F5                ==>  TX drive
  // F6                ==>  Attenuation/Preamp
  //
  switch (event->keyval) {
  case GDK_KEY_F1:
    tts_freq();
    break;
  case GDK_KEY_F2:
    tts_mode();
    break;
  case GDK_KEY_F3:
    tts_filter();
    break;
  case GDK_KEY_F4:
    tts_smeter();
    break;
  case GDK_KEY_F5:
    tts_txdrive();
    break;
  case GDK_KEY_F6:
    tts_atten();
    break;
  case GDK_KEY_space:
    if (mox) {
      g_timeout_add(ptt_delay, ext_radio_set_mox, GINT_TO_POINTER(0));
    } else {
      radio_set_mox(1);
    }
    break;
  case  GDK_KEY_d:
    vfo_step(-1);
    break;
  case GDK_KEY_u:
    vfo_step(1);
    break;
  //
  // Suggestion of Richard: using U and D for changing
  // the frequency of the "other" VFO in large steps
  // (useful for split operation)
  //
  case  GDK_KEY_U:
    vfo_id_step(1 - active_receiver->id, 10);
    break;
  case  GDK_KEY_D:
    vfo_id_step(1 - active_receiver->id, -10);
    break;
  //
  // pressing 'm' or 'M' can now be used to open the main menu.
  // this was necessary since on some systems, going full-screen
  // makes the HIDE and MENU buttons in the top right corner
  // deaf.
  //
  case GDK_KEY_m:
  case GDK_KEY_M:
    // start the main menu
    if (main_menu == NULL) {
      new_menu();
    }
    break;
  case GDK_KEY_I:
    radio_iconify();
    break;
  //
  // This is a contribution of Ron, it uses a keypad for
  // entering a frequency
  //
  case GDK_KEY_KP_0:
    vfo_num_pad(0, active_receiver->id);
    break;
  case GDK_KEY_KP_1:
    vfo_num_pad(1, active_receiver->id);
    break;
  case GDK_KEY_KP_2:
    vfo_num_pad(2, active_receiver->id);
    break;
  case GDK_KEY_KP_3:
    vfo_num_pad(3, active_receiver->id);
    break;
  case GDK_KEY_KP_4:
    vfo_num_pad(4, active_receiver->id);
    break;
  case GDK_KEY_KP_5:
    vfo_num_pad(5, active_receiver->id);
    break;
  case GDK_KEY_KP_6:
    vfo_num_pad(6, active_receiver->id);
    break;
  case GDK_KEY_KP_7:
    vfo_num_pad(7, active_receiver->id);
    break;
  case GDK_KEY_KP_8:
    vfo_num_pad(8, active_receiver->id);
    break;
  case GDK_KEY_KP_9:
    vfo_num_pad(9, active_receiver->id);
    break;
  case GDK_KEY_KP_Divide:
    vfo_num_pad(-1, active_receiver->id);
    break;
  case GDK_KEY_KP_Multiply:
    vfo_num_pad(-2, active_receiver->id);
    break;
  case GDK_KEY_KP_Add:
    vfo_num_pad(-3, active_receiver->id);
    break;
  case GDK_KEY_KP_Enter:
    vfo_num_pad(-4, active_receiver->id);
    break;
  //
  // Some countries (e.g. Germany) do not have a "decimal point"
  // in a properly localised OS. In Germany we have a comma instead.
  // A quick-and-dirty fix accepts both a decimal and a comma
  // (a.k.a. separator) here.
  //
  case GDK_KEY_KP_Decimal:
  case GDK_KEY_KP_Separator:
    vfo_num_pad(-5, active_receiver->id);
    break;
  case GDK_KEY_KP_Subtract:
    vfo_num_pad(-6, active_receiver->id);
    break;
  default:
    // not intercepted, so handle downstream
    ret = FALSE;
    break;
  }
  g_idle_add(ext_vfo_update, NULL);
  return ret;
}

void radio_stop_radio(void) {
  ASSERT_SERVER();
  if (transmitter != NULL) {
    t_print("%s: TX: stop display update\n", __func__);
    transmitter->displaying = 0;
    tx_set_displaying(transmitter);
    t_print("%s: TX id=%d: close\n", __func__, transmitter->id);
    tx_close(transmitter);
  }
  for (int i = 0; i < RECEIVERS; i++) {
    t_print("%s: RX id=%d: stop display update\n", __func__, receiver[i]->id);
    receiver[i]->displaying = 0;
    rx_set_displaying(receiver[i]);
    t_print("%s: RX id=%d: close\n", __func__, receiver[i]->id);
    rx_close(receiver[i]);
  }
}

static void choose_vfo_layout(void) {
  //
  // choose largest possible VFO layout that fits
  //
  const VFO_BAR_LAYOUT *vfl = vfo_layout_list;
  int avail = display_width[display_size] - MENU_WIDTH;
  for (;;) {
    if (vfl->width < 0) {
      vfl--;
      break;
    }
    int need = vfl->min_meter;
    if (!extended_meter) { need = (2 * need) / 3; }
    if (vfl->width + need <= avail) { break; }
    vfl++;
  }
  current_vfo_layout = vfl;
  METER_WIDTH = (2 * current_vfo_layout->min_meter) / 3;
  if (extended_meter) {
    ADD_METER_WIDTH = current_vfo_layout->min_meter / 3;
  } else {
    ADD_METER_WIDTH = 0;
  }
  VFO_HEIGHT = current_vfo_layout->height;
  int spare = display_width[display_size] - MENU_WIDTH - current_vfo_layout->min_meter - current_vfo_layout->width;
  //
  // If there is more space, extend both meters
  //
  if (spare > 0) {
    if (ADD_METER_WIDTH > 0) {
      METER_WIDTH += (2 * spare / 3);
      ADD_METER_WIDTH += spare / 3;
    } else {
      METER_WIDTH += spare;
    }
  }
  //
  // If there was *much* horizontal space, meters may have become too large
  //
  if (METER_WIDTH > 2 * VFO_HEIGHT) { METER_WIDTH = 2 * VFO_HEIGHT; }
  if (ADD_METER_WIDTH > VFO_HEIGHT) { ADD_METER_WIDTH = VFO_HEIGHT; }
  METER_WIDTH += ADD_METER_WIDTH;
  VFO_WIDTH = display_width[display_size] - MENU_WIDTH - METER_WIDTH;
  //t_print("%s: VFO width = %d(%d) pixels meter=%d\n", __func__, current_vfo_layout->width, VFO_WIDTH, METER_WIDTH);
}

static guint full_screen_timeout = 0;

static int set_full_screen(gpointer data) {
  full_screen_timeout = 0;
  int flag = GPOINTER_TO_INT(data);
  //
  // Put the top window in full-screen mode, if full_screen is set
  //
  if (flag) {
    //
    // Window-to-fullscreen-transition
    //
    gtk_window_fullscreen_on_monitor(GTK_WINDOW(top_window), screen, this_monitor);
  } else {
    //
    // FullScreen to window transition. Place window in the center of the screen
    //
    gtk_window_move(GTK_WINDOW(top_window),
                    (display_width[0] - display_width[display_size]) / 2,
                    (display_height[0] - display_height[display_size]) / 2);
  }
  return G_SOURCE_REMOVE;
}

void radio_iconify(void) {
  //
  // "Iconifying" the top window does not (always) work when operating in
  // full-screen mode.
  //
  gtk_window_iconify(GTK_WINDOW(top_window));
}

void radio_reconfigure_screen(void) {
  GdkWindow *gw = gtk_widget_get_window(top_window);
  GdkWindowState ws = gdk_window_get_state(GDK_WINDOW(gw));
  int last_fullscreen = SET(ws & GDK_WINDOW_STATE_FULLSCREEN);
  int my_fullscreen = SET(display_size == 0);  // this will not change during this procedure
  //
  // Cancel any pending "full screen" transitions
  //
  if (full_screen_timeout > 0) {
    g_source_remove(full_screen_timeout);
    full_screen_timeout = 0;
  }
  //
  // Re-configure the piHPSDR screen after dimensions have changed
  // Start with removing the toolbar, the slider area and the zoom/pan area
  // (these will be re-constructed in due course)
  //
  int my_width  = display_width[display_size];
  int my_height = display_height[display_size];
  choose_vfo_layout();
  //
  // Change sizes of main window, Hide and Menu buttons, meter, and vfo
  //
  if (last_fullscreen && !my_fullscreen) {
    //
    // A full-screen to window transition
    //
    gtk_window_unfullscreen(GTK_WINDOW(top_window));
  }
  if (!last_fullscreen && my_fullscreen) {
    //
    // A window-to-fullscreen transition
    // here we move the window, the transition is then
    // scheduled at the end of this function
    //
    gtk_window_move(GTK_WINDOW(top_window), 0, 0);
  }
  gtk_window_resize(GTK_WINDOW(top_window), my_width, my_height);
  gtk_widget_set_size_request(hide_b, MENU_WIDTH, VFO_HEIGHT / 2);
  gtk_widget_set_size_request(menu_b, MENU_WIDTH, VFO_HEIGHT / 2);
  gtk_widget_set_size_request(meter,  METER_WIDTH, VFO_HEIGHT);
  gtk_widget_set_size_request(vfo_panel, VFO_WIDTH, VFO_HEIGHT);
  //
  // Move Hide and Menu buttons, meter to new position
  //
  gtk_fixed_move(GTK_FIXED(fixed), menu_b, VFO_WIDTH + METER_WIDTH, 0);
  gtk_fixed_move(GTK_FIXED(fixed), hide_b, VFO_WIDTH + METER_WIDTH, VFO_HEIGHT / 2);
  gtk_fixed_move(GTK_FIXED(fixed), meter, VFO_WIDTH, 0);
  //
  // Adjust position of the TX panel.
  // This must even be done in duplex mode, if we switch back
  // to non-duplex in the future.
  //
  if (transmitter != NULL) {
    transmitter->x = 0;
    transmitter->y = VFO_HEIGHT;
  }
  //
  // This re-creates all the panels and the Toolbar/Slider/Zoom area
  //
  radio_reconfigure();
  if (last_fullscreen != my_fullscreen) {
    //
    // For some reason, going to full-screen immediately does not
    // work on MacOS, so do this after 1 second. The same applies
    // to moving the window to the new position after a fullscreen-
    // to-window transition.
    // Note this "delayed transition" may cause all sorts of problems.
    //
    full_screen_timeout = g_timeout_add(1000, set_full_screen, GINT_TO_POINTER(my_fullscreen));
  }
  g_idle_add(ext_vfo_update, NULL);
}

void radio_reconfigure(void) {
  int i;
  int y;
  t_print("%s: receivers=%d\n", __func__, receivers);
  int my_height = display_height[display_size];
  int my_width  = display_width[display_size];
  rx_height = my_height - VFO_HEIGHT;
  //
  // Many "large" displays have many pixels, but also a higher
  // pixel density. Therefore, increase the toolbar height such
  // that those buttons have at least one finger's height on
  // a touch screen
  //
  if (my_height < 560) {
    TOOLBAR_HEIGHT = 30;
    SLIDERS_HEIGHT = 50;
  } else if (my_height < 720) {
    TOOLBAR_HEIGHT = 40;
    SLIDERS_HEIGHT = 55;
  } else {
    TOOLBAR_HEIGHT = 50;
    SLIDERS_HEIGHT = 60;
  }
  rx_height -= SLIDERS_HEIGHT * slider_rows;
  rx_height -= TOOLBAR_HEIGHT * toolbar_rows;
  y = VFO_HEIGHT;
  // if there is only one receiver, both cases here do the same.
  if (rx_stack_horizontal) {
    int x = 0;
    for (i = 0; i < receivers; i++) {
      RECEIVER *rx = receiver[i];
      g_mutex_lock(&rx->display_mutex);
      rx->width = my_width / receivers;
      rx_update_width(rx);
      rx_reconfigure(rx, rx_height);
      if (!radio_is_transmitting() || duplex) {
        gtk_fixed_move(GTK_FIXED(fixed), rx->panel, x, y);
      }
      g_mutex_unlock(&rx->display_mutex);
      rx->x = x;
      rx->y = y;
      x = x + my_width / receivers;
    }
    y = y + rx_height;
  } else {
    for (i = 0; i < receivers; i++) {
      RECEIVER *rx = receiver[i];
      g_mutex_lock(&rx->display_mutex);
      rx->width = my_width;
      rx_update_width(rx);
      rx_reconfigure(rx, rx_height / receivers);
      if (!radio_is_transmitting() || duplex) {
        gtk_fixed_move(GTK_FIXED(fixed), rx->panel, 0, y);
      }
      g_mutex_unlock(&rx->display_mutex);
      rx->x = 0;
      rx->y = y;
      y += rx_height / receivers;
    }
  }
  if (slider_rows > 0) {
    sliders_create(my_width, SLIDERS_HEIGHT, slider_rows);
    sliders_show_sliders(y);
    y += SLIDERS_HEIGHT * slider_rows;
  } else {
    sliders_destroy();
  }
  if (toolbar_rows > 0) {
    toolbar_create(my_width, TOOLBAR_HEIGHT, toolbar_rows);
    toolbar_show(y);
  } else {
    toolbar_destroy();
  }
  if (transmitter != NULL && !duplex) {
    tx_reconfigure(transmitter, my_width, my_width, rx_height);
    if (radio_is_transmitting()) {
      gtk_fixed_move(GTK_FIXED(fixed), transmitter->panel, 0, VFO_HEIGHT);
    }
  }
}

//
// These variables are set in hideall_cb and read
// in radio_save_state.
// If the props file is written while "Hide"-ing,
// these values are written instead of the current
// hide/show status of the Zoom/Sliders/Toolbar area.
//
static int hide_status = 0;
static int old_tool = 0;
static int old_slid = 0;

static gboolean hideall_cb  (GtkWidget *widget, GdkEventButton *event, gpointer data) {
  //
  // radio_reconfigure must not be called during TX
  //
  if (radio_is_transmitting()) {
    if (!duplex) { return TRUE; }
  }
  if (hide_status == 0) {
    //
    // Hide everything but store old status
    //
    hide_status = 1;
    gtk_button_set_label(GTK_BUTTON(hide_b), "Show");
    old_slid = slider_rows;
    old_tool = toolbar_rows;
    toolbar_rows = slider_rows = 0;
    radio_reconfigure();
  } else {
    //
    // Re-display everything
    //
    hide_status = 0;
    gtk_button_set_label(GTK_BUTTON(hide_b), "Hide");
    slider_rows = old_slid;
    toolbar_rows = old_tool;
    radio_reconfigure();
  }
  return TRUE;
}

// cppcheck-suppress constParameterCallback
static gboolean menu_cb (GtkWidget *widget, GdkEventButton *event, gpointer data) {
  new_menu();
  return TRUE;
}

static void radio_create_visual(void) {
  int y = 0;
  fixed = gtk_fixed_new();
  //
  // The next statement takes care topgrid does not get destroyed
  // when removing it from top_window. It seems it is not used
  // any longer but the statement can also not do any harm.
  //
  g_object_ref(topgrid);
  gtk_container_remove(GTK_CONTAINER(top_window), topgrid);
  gtk_container_add(GTK_CONTAINER(top_window), fixed);
  int my_height = display_height[display_size];
  int my_width  = display_width[display_size];
  VFO_WIDTH = my_width - MENU_WIDTH - METER_WIDTH;
  vfo_panel = vfo_init(VFO_WIDTH, VFO_HEIGHT);
  gtk_fixed_put(GTK_FIXED(fixed), vfo_panel, 0, y);
  meter = meter_init(METER_WIDTH, VFO_HEIGHT);
  gtk_fixed_put(GTK_FIXED(fixed), meter, VFO_WIDTH, y);
  menu_b = gtk_button_new_with_label("Menu");
  gtk_widget_set_name(menu_b, "menubutton");
  gtk_widget_set_size_request (menu_b, MENU_WIDTH, VFO_HEIGHT / 2);
  g_signal_connect (menu_b, "button-press-event", G_CALLBACK(menu_cb), NULL) ;
  gtk_fixed_put(GTK_FIXED(fixed), menu_b, VFO_WIDTH + METER_WIDTH, y);
  y += VFO_HEIGHT / 2;
  hide_b = gtk_button_new_with_label("Hide");
  gtk_widget_set_name(hide_b, "hidebutton");
  gtk_widget_set_size_request (hide_b, MENU_WIDTH, VFO_HEIGHT / 2);
  g_signal_connect(hide_b, "button-press-event", G_CALLBACK(hideall_cb), NULL);
  gtk_fixed_put(GTK_FIXED(fixed), hide_b, VFO_WIDTH + METER_WIDTH, y);
  y += VFO_HEIGHT / 2;
  rx_height = my_height - VFO_HEIGHT;
  rx_height -= SLIDERS_HEIGHT * slider_rows;
  rx_height -= TOOLBAR_HEIGHT * toolbar_rows;
  //
  // To be on the safe side, we create ALL receiver panels here
  // If upon startup, we only should display one panel, we do the switch below
  //
  for (int i = 0; i < RECEIVERS; i++) {
    if (radio_is_remote) {
      rx_create_remote(receiver[i]);
    } else {
      receiver[i] = rx_create_receiver(CHANNEL_RX0 + i, my_width, rx_height / RECEIVERS);
      rx_set_squelch(receiver[i]);
    }
    receiver[i]->x = 0;
    receiver[i]->y = y;
    // Upon startup, if RIT or CTUN is active, tell WDSP.
    receiver[i]->displaying = 1;
    if (!radio_is_remote) {
      rx_set_displaying(receiver[i]);
      rx_set_offset(receiver[i]);
    }
    gtk_fixed_put(GTK_FIXED(fixed), receiver[i]->panel, 0, y);
    g_object_ref((gpointer)receiver[i]->panel);
    y += rx_height / RECEIVERS;
  }
  active_receiver = receiver[0];
  //
  // Since we start with RX1 as the active receiver,
  // make sure this one is also selected on the server
  //
  send_rx_select(cl_sock_tcp, 0);
  if (!radio_is_remote) {
    //
    // This is to detect illegal accesses to the PS receivers
    //
    receiver[PS_RX_FEEDBACK] = NULL;
    receiver[PS_TX_FEEDBACK] = NULL;
    transmitter = NULL;
    //
    int radio_has_transmitter = 0;
    switch (protocol) {
    case ORIGINAL_PROTOCOL:
    case NEW_PROTOCOL:
      radio_has_transmitter = 1;
      break;
    case SOAPYSDR_PROTOCOL:
      radio_has_transmitter = (radio->soapy.tx_channels != 0);
      break;
    }
    if (radio_has_transmitter) {
      if (duplex) {
        transmitter = tx_create_transmitter(CHANNEL_TX, 4 * tx_dialog_width, tx_dialog_width, tx_dialog_height);
      } else {
        transmitter = tx_create_transmitter(CHANNEL_TX, my_width, my_width, rx_height);
      }
      radio_calc_drive_level(0);
      if (protocol == NEW_PROTOCOL || protocol == ORIGINAL_PROTOCOL) {
        tx_ps_set_sample_rate(transmitter, protocol == NEW_PROTOCOL ? 192000 : active_receiver->sample_rate);
        receiver[PS_TX_FEEDBACK] = rx_create_pure_signal_receiver(PS_TX_FEEDBACK,
          protocol == ORIGINAL_PROTOCOL ? active_receiver->sample_rate : 192000, my_width, transmitter->fps);
        receiver[PS_RX_FEEDBACK] = rx_create_pure_signal_receiver(PS_RX_FEEDBACK,
          protocol == ORIGINAL_PROTOCOL ? active_receiver->sample_rate : 192000, my_width, transmitter->fps);
      }
    }
  } else {
    if (duplex) {
      transmitter->width = tx_dialog_width;
      transmitter->pixels = 4 * tx_dialog_width;
    } else {
      transmitter->width = my_width;
      transmitter->pixels = my_width;
    }
    if (transmitter->pixel_samples != NULL) {
      g_free(transmitter->pixel_samples);
    }
    transmitter->pixel_samples = g_new(float, transmitter->pixels);
    tx_create_remote(transmitter);
  }
  //
  // Transmitter initialization if radio is remote
  //
  if (transmitter != NULL) {
    transmitter->x = 0;
    transmitter->y = VFO_HEIGHT;
  }
  //
  // Set parameters for the internal keyer.
  // This will init the local keyer if enabled
  //
  keyer_update();
  if (!radio_is_remote) {
    switch (protocol) {
    case ORIGINAL_PROTOCOL:
      old_protocol_init(receiver[0]->sample_rate);
      break;
    case NEW_PROTOCOL:
      new_protocol_init();
      break;
    case SOAPYSDR_PROTOCOL:
#ifdef SOAPYSDR
      soapy_protocol_init();
#endif
      break;
    }
  }
  if (slider_rows > 0) {
    sliders_create(my_width, SLIDERS_HEIGHT, slider_rows);
    sliders_show_sliders(y);
    y += SLIDERS_HEIGHT * slider_rows;
  }
  if (toolbar_rows > 0) {
    toolbar_create(my_width, TOOLBAR_HEIGHT, toolbar_rows);
    toolbar_show(y);
  }
  //
  // Now, if there should only one receiver be displayed
  // at startup, do the change. We must momentarily fake
  // the number of receivers otherwise radio_change_receivers
  // will do nothing.
  //
  t_print("%s: receivers=%d RECEIVERS=%d\n", __func__, receivers, RECEIVERS);
  if (receivers != RECEIVERS) {
    int r = receivers;
    receivers = RECEIVERS;
    if (radio_is_remote) {
      radio_client_change_receivers(GINT_TO_POINTER(r));
    } else {
      radio_change_receivers(r);
    }
  }
  gtk_widget_show_all (top_window);             // ... this shows both the HPSDR and C25 preamp/att sliders
  g_idle_add(sliders_att_type_changed, NULL);   // ... and this hides the „wrong“ ones.
}

void radio_stop_program(void) {
  t_print("%s: Start shutdown sequence...\n", __func__);
  radio_save_state();
  t_print("%s: Preferences written to %s\n", __func__, property_path);
#ifdef GPIO
  gpio_close();
  t_print("%s: GPIO closed\n", __func__);
#endif
  if (rigctl_tcp_enable) {
    shutdown_tcp_rigctl();
    t_print("%s: TCP CAT closed\n", __func__);
  }
  for (int id = 0; id < MAX_SERIAL; id++) {
    if (SerialPorts[id].enable) {
      disable_serial_rigctl(id);
      t_print("%s: Serial CAT(%d) closed\n", __func__, id);
    }
  }
  if (SerialPorts[MAX_SERIAL].enable) {
    disable_serial_ptt(MAX_SERIAL);
    t_print("%s: Serial PTT closed\n", __func__);
  }
#ifdef TCI
  if (tci_enable) {
    shutdown_tci();
    t_print("%s: TCI closed\n", __func__);
  }
#endif
  dxcluster_shutdown(); // save spots, close sqLITE
  t_print("%s: DX Cluster closed\n", __func__);
  if (!radio_is_remote) {
    //
    // Before the protocol goes away: the analysis thread is still writing
    // auto_div_cos/auto_div_sin, and radio_save_state() below reads them. Stopping
    // it here keeps the saved pair consistent rather than a cos from one
    // update and a sin from the next.
    //
    diversity_auto_stop();
    t_print("%s: diversity analysis stopped\n", __func__);
    radio_protocol_stop();
    t_print("%s: protocol stopped\n", __func__);
    radio_stop_radio();
    t_print("%s: radio stopped\n", __func__);
    if (have_saturn_xdma) {
      saturn_exit();
      t_print("%s: SATURN code stopped\n", __func__);
    }
  }
}

void radio_exit_program(void) {
  radio_stop_program();
  _exit(0);
}

void radio_shutdown(void) {
  radio_stop_program();
  //
  // The following call may fail (e.g. missing admin privileges),
  // in this case the program simply exits.
  //
#ifdef __APPLE__
  (void) system("shutdown -h now");
#else
  (void) system("sudo shutdown -h -P now");
#endif
  _exit(0);
}

void radio_reboot(void) {
  radio_stop_program();
  //
  // The following call may fail (e.g. missing admin privileges),
  // in this case the program simply exits.
  //
  (void) system("sudo reboot");
  _exit(0);
}

void radio_start_radio(void) {
  //
  // Debug code. Placed here at the start of the program. piHPSDR  implicitly assumes
  //             that the entries in the action table (actions.c) are sorted by their
  //             action enum values (actions.h).
  //             This will produce no output if the ActionTable is sorted correctly.
  //             If the warning appears, correct the order of actions in actions.h
  //             and re-compile.
  //
  for (enum ACTION i = 0; i < ACTIONS; i++) {
    if (i != ActionTable[i].action) {
      t_print("%s: WARNING: action table messed up\n", __func__);
      t_print("%s: WARNING: Position %d Action=%d str=%s\n", __func__, i,
              ActionTable[i].action, ActionTable[i].button_str);
    }
  }
  gdk_window_set_cursor(gtk_widget_get_window(top_window), gdk_cursor_new(GDK_WATCH));
  rigctl_start_cw_thread(); // do this early and once
  //
  // The behaviour of pop-up menus (Combo-Boxes) can be set to
  // "mouse friendly" (standard case) and "touchscreen friendly"
  // menu pops up upon press, and stays upon release, and the selection can
  // be made with a second press).
  //
  // Here we set it to "touch-screen friendly" by default, since it does
  // not harm MUCH if it set to touch-screen for a mouse, but it can be
  // it VERY DIFFICULT if "mouse friendly" settings are encountered with
  // a touch screen.
  //
  // The setting can be changed in the RADIO menu and is stored in the
  // props file, so will be restored therefrom as well.
  //
  optimize_for_touchscreen = 1;
  protocol = radio->protocol;
  device = radio->device;
  if (device == DEVICE_HERMES_LITE2) {
    if (realpath("/dev/radioberry", NULL) != NULL) {
      //
      // This is a RadioBerry.
      //
      if (radio->software_version < 732) {
        have_radioberry1 = 1;
      } else if (radio->software_version < 750) {
        have_radioberry2 = 1;
      } else {
        have_radioberry3 = 1;
      }
    }
  }
  if (device == SOAPYSDR_USB_DEVICE) {
    have_lime  = NOT(strcmp(radio->name, "lime"));
    have_pluto = NOT(strcmp(radio->name, "plutosdr"));
  }
  if (device == NEW_DEVICE_SATURN && (strcmp(radio->network.interface_name, "XDMA") == 0)) {
    //
    // Note this is different from have_g2v1 and have_g2v2 since have_saturn_xdma is only
    // set if we are actually running the radio via XDMA.
    //
    have_saturn_xdma = 1;
  }
#ifdef GPIO
  //
  // Post-pone GPIO initialization until here.
  // We must first set the RadioBerry/XDMA flags from
  // which gpio_init() deduces which GPIO lines NOT to use.
  //
  // Note gpio_init() is a no-op if have_g2v2.
  //
  gpio_init();
#endif
  for (int id = 0; id <= MAX_SERIAL; id++) {
    //
    // Apply some default values. The name ttyACMx is suitable for
    // USB-serial adapters on Linux
    //
    SerialPorts[id].enable = 0;
    SerialPorts[id].andromeda = 0;
    SerialPorts[id].speed = 0;
    SerialPorts[id].autoreporting = 0;
    SerialPorts[id].g2 = 0;
    snprintf(SerialPorts[id].port, sizeof(SerialPorts[id].port), "/dev/ttyACM%d", id);
  }
  //
  // On G2-Ultra systems, we need to know the serial port used for the
  // connection to the uC of the panel. This could be a uart or a
  // USB connection. We go through a list of "bona fide" device names
  // and take the first "match".
  //
  // This list is *only* queried
  //
  // Note any serial setting set by this mechanism now is read-only
  //
  if (have_g2v2) {
    for (SaturnSerialPort *ChkSerial = SaturnSerialPortsList; ChkSerial->port != NULL; ChkSerial++) {
      const char *cp = realpath(ChkSerial->port, NULL);
      if (cp != NULL) {
        SerialPorts[MAX_SERIAL - 1].enable = 1;
        SerialPorts[MAX_SERIAL - 1].andromeda = 1;
        SerialPorts[MAX_SERIAL - 1].speed = ChkSerial->speed;
        SerialPorts[MAX_SERIAL - 1].autoreporting = 0;
        SerialPorts[MAX_SERIAL - 1].g2 = 1;
        snprintf(SerialPorts[MAX_SERIAL - 1].port, sizeof(SerialPorts[MAX_SERIAL - 1].port), "%s", cp);
        t_print("%s: serial port %s ==> %s used for G2 panel with %d baud\n", __func__,
                ChkSerial->port, cp, ChkSerial->baud_as_integer);
        break;
      } else {
        t_print("%s: serial port %s not found.\n", __func__, ChkSerial->port);
      }
    }
  } else {
#ifdef GPIO
    if (controller == CONTROLLER3) {
      const char *cp = realpath("/dev/serial/by-id/g2-front-9600", NULL);
      if (cp != NULL) {
        SerialPorts[MAX_SERIAL - 1].enable = 1;
        SerialPorts[MAX_SERIAL - 1].andromeda = 1;
        SerialPorts[MAX_SERIAL - 1].speed = B9600;
        SerialPorts[MAX_SERIAL - 1].autoreporting = 0;
        SerialPorts[MAX_SERIAL - 1].g2 = 1;
        snprintf(SerialPorts[MAX_SERIAL - 1].port, sizeof(SerialPorts[MAX_SERIAL - 1].port), "%s", cp);
        t_print("%s: serial %s used for CONTROLLER3 (9600 baud)\n", __func__, cp);
      } else {
        t_print("%s: CONTROLLER3: /dev/serial/by-id/g2-front-9600 not found!\n", __func__);
      }
    }
#endif
  }
  if (device == DEVICE_METIS || device == DEVICE_OZY || device == NEW_DEVICE_ATLAS) {
    //
    // by default, assume there is a penelope board (no PennyLane)
    // when using an ATLAS bus system, to avoid TX overdrive due to
    // missing IQ scaling. Furthermore, piHPSDR assumes the presence
    // of a Mercury board, so use that as the default clock source
    // (until changed in the RADIO menu)
    //
    atlas_penelope = 1;                 // TX present, do IQ scaling
    atlas_clock_source_10mhz = 2;       // default: Mercury
    atlas_clock_source_128mhz = 1;      // default: Mercury
    atlas_mic_source = 1;               // default: Mic source = Penelope
  }
  // set the default power output and max drive value
  drive_min = 0.0;
  drive_max = 100.0;
  switch (device) {
  case DEVICE_METIS:
  case DEVICE_OZY:
  case NEW_DEVICE_ATLAS:
    pa_power = PA_1W;
    break;
  case DEVICE_HERMES_LITE2:
  case NEW_DEVICE_HERMES_LITE2:
    pa_power = PA_5W;
    break;
  case DEVICE_STEMLAB:
  case DEVICE_HERMES2:      // most likely, this is an Anan-10E
  case NEW_DEVICE_HERMES2:
    pa_power = PA_10W;
    break;
  case DEVICE_HERMES:
  case DEVICE_ANGELIA:
  case DEVICE_ORION:
  case DEVICE_STEMLAB_Z20:
  case DEVICE_G2E:
  case NEW_DEVICE_HERMES:
  case NEW_DEVICE_ANGELIA:
  case NEW_DEVICE_ORION:
  case NEW_DEVICE_SATURN:  // make 100W the default for G2
  case NEW_DEVICE_G2E:
    pa_power = PA_100W;
    break;
  case DEVICE_ORION2:
  case NEW_DEVICE_ORION2:
    pa_power = PA_100W; // Anan-800 needs to update this in the RADIO menu
    break;
  case SOAPYSDR_USB_DEVICE:
    drive_min = radio->soapy.tx.gain_min;
    drive_max = radio->soapy.tx.gain_max;
    pa_power = PA_1W;
    break;
  default:
    pa_power = PA_1W;
    break;
  }
  drive_digi_max = drive_max; // To be updated when reading props file
  for (int i = 0; i < 11; i++) {
    pa_trim[i] = i * pa_power_list[pa_power] * 0.1;
  }
  //
  // Set various capabilities, depending in the radio model
  //
  switch (device) {
  case DEVICE_METIS:
  case DEVICE_OZY:
  case NEW_DEVICE_ATLAS:
    // no step attenuator, but a switchable preamp
    have_alex_att = 1;
    have_preamp = 1;
    have_dither = 1;
    break;
  case DEVICE_HERMES:
  case DEVICE_HERMES2:
  case DEVICE_ANGELIA:
  case DEVICE_ORION:
  case NEW_DEVICE_HERMES:
  case NEW_DEVICE_HERMES2:
  case NEW_DEVICE_ANGELIA:
  case NEW_DEVICE_ORION:
    // ALEX att, step attenuator, but preamp is non-switchable
    have_dither = 1;
    have_rx_att = 1;
    have_alex_att = 1;
    break;
  case DEVICE_ORION2:
  case DEVICE_G2E:
  case NEW_DEVICE_ORION2:
  case NEW_DEVICE_SATURN:
  case NEW_DEVICE_G2E:
    // no ALEX att
    have_dither = 1;
    have_rx_att = 1;
    break;
  case DEVICE_HERMES_LITE:
  case DEVICE_HERMES_LITE2:
  case NEW_DEVICE_HERMES_LITE:
  case NEW_DEVICE_HERMES_LITE2:
    //
    // Note: HL2 does not have Dither and Random.
    //       BUT: the Dither bit is hi-jacked without documentation (!)
    //       for a "band voltage" output, see:
    //       https://github.com/softerhardware/Hermes-Lite2/wiki/Band-Volts
    //       ... so we will show the Dither and Random checkboxes in the RX menu
    //
    have_dither = 1;
    have_rx_gain = 1;
    break;
  case SOAPYSDR_USB_DEVICE:
    soapy_iqswap = 1;  // This is the default
    have_rx_gain = 1;
    break;
  case DEVICE_STEMLAB:
    // This one has switchable attenuators and preamps
    // if filter_board == CHARLY25
    break;
  default:
    //
    // DEFAULT: we have a step attenuator nothing else
    //
    have_rx_att = 1;
    break;
  }
  //
  // The GUI expects that we either have a gain or an attenuation slider,
  // but not both. This check is pure paranoia, the code above should
  // never set both.
  //
  if (have_rx_gain) {
    have_rx_att = 0;
  }
  char p[32];
  char version[32];
  char ip[32];
  char iface[64];
  char text[1024];
  switch (protocol) {
  case ORIGINAL_PROTOCOL:
    snprintf(p, sizeof(p), "Protocol 1");
    snprintf(version, sizeof(version), "v%d.%d",
             radio->software_version / 10,
             radio->software_version % 10);
    snprintf(ip, sizeof(ip), "%s", inet_ntoa(radio->network.address.sin_addr));
    snprintf(iface, sizeof(iface), "%s", radio->network.interface_name);
    break;
  case NEW_PROTOCOL:
    snprintf(p, sizeof(p), "Protocol 2");
    snprintf(version, sizeof(version), "v%d.%d",
             radio->software_version / 10,
             radio->software_version % 10);
    snprintf(ip, sizeof(ip), "%s", inet_ntoa(radio->network.address.sin_addr));
    snprintf(iface, sizeof(iface), "%s", radio->network.interface_name);
    break;
  case SOAPYSDR_PROTOCOL:
    snprintf(p, sizeof(p), "SoapySDR");
    snprintf(version, sizeof(version), "%4.20s v%d.%d.%d",
             radio->soapy.driver_key,
             (radio->software_version % 10000) / 100,
             (radio->software_version % 100) / 10,
             radio->software_version % 10);
    break;
  }
  //
  // "Starting" message in status text
  // Note for OZY devices, the name is "Ozy USB"
  //
  snprintf(text, sizeof(text), "Starting %s (%s %s)",
           radio->name,
           p,
           version);
  status_text(text);
  //
  // text for top bar of piHPSDR Window
  //
  switch (protocol) {
  case ORIGINAL_PROTOCOL:
  case NEW_PROTOCOL:
    if (have_saturn_xdma) {
      // radio has no ip and MAC
      snprintf(text, sizeof(text), "piHPSDR: %s (%s v%d) on %s",
               radio->name,
               p,
               radio->software_version,
               iface);
    } else if (device == DEVICE_OZY) {
      // radio has no ip, and name is "Ozy USB"
      snprintf(text, sizeof(text), "piHPSDR: %s (%s %s)",
               radio->name,
               p,
               version);
    } else {
      // radio MAC address removed from the top bar otherwise
      // it does not fit  in windows 640 pixels wide.
      // if needed, the MAC address of the radio can be
      // found in the ABOUT menu.
      snprintf(text, sizeof(text), "piHPSDR: %s (%s %s) %s on %s",
               radio->name,
               p,
               version,
               ip,
               iface);
    }
    break;
  case SOAPYSDR_PROTOCOL:
    snprintf(text, sizeof(text), "piHPSDR: %s (%s %s)",
             radio->name,
             p,
             version);
    break;
  }
  gtk_window_set_title (GTK_WINDOW (top_window), text);
  //
  // determine name of the props file
  //
  switch (device) {
  case DEVICE_OZY:
    snprintf(property_path, sizeof(property_path), "ozy.props");
    break;
  case SOAPYSDR_USB_DEVICE:
    snprintf(property_path, sizeof(property_path), "%s.props", radio->name);
    //
    // The LimeSDR comes in two variants, a full-fledged one with 2RX,
    // and a LimeSDR-Mini with 1RX. The driver (and thus the radio name)
    // is "lime" in both cases, but allow them to have distinct props
    // files. The same may apply to other radios e.g. the Pluto as well,
    // but for the sake of backwards compatibility this "hook" is currently
    // only activated for the LIME.
    //
    if (have_lime && radio->soapy.rx_channels > 1) {
      snprintf(property_path, sizeof(property_path), "%s-2rx.props", radio->name);
    }
    break;
  default:
    if (have_saturn_xdma) {
      snprintf(property_path, sizeof(property_path), "saturn.xdma.props");
    } else {
      snprintf(property_path, sizeof(property_path), "%02X-%02X-%02X-%02X-%02X-%02X.props",
               radio->network.mac_address[0],
               radio->network.mac_address[1],
               radio->network.mac_address[2],
               radio->network.mac_address[3],
               radio->network.mac_address[4],
               radio->network.mac_address[5]);
    }
    break;
  }
  for (unsigned int i = 0; i < strlen(property_path); i++) {
    if (property_path[i] == '/') { property_path[i] = '.'; }
    if (property_path[i] == ' ') { property_path[i] = '-'; }
  }
  //
  // Determine number of ADCs in the device
  //
  switch (device) {
  case DEVICE_METIS:
  case DEVICE_OZY:
  case DEVICE_HERMES:
  case DEVICE_HERMES2:
  case DEVICE_HERMES_LITE:
  case DEVICE_HERMES_LITE2:
  case DEVICE_G2E:
  case NEW_DEVICE_ATLAS:
  case NEW_DEVICE_HERMES:
  case NEW_DEVICE_HERMES2:
  case NEW_DEVICE_HERMES_LITE:
  case NEW_DEVICE_HERMES_LITE2:
  case NEW_DEVICE_G2E:
    //
    // METIS/OZY: if two mercury cards are detected in old_protocol.c,
    // then RX1 and RX2 are hard-wired to ADC1 and ADC2. We keep
    // n_adc = 1 since this setup does not support DIVERSITY.
    n_adc = 1;
    break;
  case SOAPYSDR_USB_DEVICE:
    if (radio->soapy.rx_channels > 1) {
      // This is to allow DIVERSITY in the future
      n_adc = 2;
    } else {
      n_adc = 1;
    }
    break;
  default:
    n_adc = 2;
    break;
  }
  adc[0].antenna = 0;
  adc[0].attenuation = 0;
  adc[0].gain = 0;
  adc[0].min_gain = 0.0;
  adc[0].max_gain = 100.0;
  adc[0].agc = 0;
  adc[0].dither = 0;
  adc[0].random = 0;
  adc[0].preamp = 0;
  adc[0].antenna = 0;
  adc[0].alex_attenuation = 0;
  adc[0].filter_bypass = 0;
  adc[0].overload = 0;
  adc[1].antenna = 0;
  adc[1].attenuation = 0;
  adc[1].gain = 0;
  adc[1].min_gain = 0.0;
  adc[1].max_gain = 100.0;
  adc[1].agc = 0;
  adc[1].dither = 0;
  adc[1].random = 0;
  adc[1].preamp = 0;
  adc[1].antenna = 0;
  adc[1].alex_attenuation = 0;
  adc[1].filter_bypass = 0;
  adc[1].overload = 0;
  adc[2].antenna = 0;  // PS RX feedback antenna
  //
  // Set device-specific defaults. All these may be changed
  // in the GUI and are then over-written from the props file
  // in subsequent runs.
  //
  switch (device) {
  case DEVICE_STEMLAB:
  case DEVICE_STEMLAB_Z20:
    filter_board = CHARLY25;
    break;
  case DEVICE_HERMES_LITE:
  case DEVICE_HERMES_LITE2:
  case NEW_DEVICE_HERMES_LITE:
  case NEW_DEVICE_HERMES_LITE2:
    // The "magic values" here are for the AD98656 chip that is used in radios
    // such as the HermesLite and the RadioBerry. This is a best estimate and
    // will be overwritten with SOAPY-discovered data, and later with
    // data from the props file.
    //
    rx_gain_calibration = 14;
    adc[0].min_gain = -12.0;
    adc[0].max_gain = +48.0;
    adc[0].gain = rx_gain_calibration;
    adc[1].min_gain = -12.0;
    adc[1].max_gain = +48.0;
    adc[1].gain = rx_gain_calibration;
    filter_board = N2ADR;
    radio_n2adr_oc_settings(); // Apply default OC settings for N2ADR board
    break;
  case SOAPYSDR_USB_DEVICE:
    adc[0].min_gain = radio->soapy.rx[0].gain_min;
    adc[0].max_gain = radio->soapy.rx[0].gain_max;
    rx_gain_calibration = 0.7 * adc[0].min_gain + 0.3 * adc[0].max_gain;
    adc[0].gain = rx_gain_calibration;
    adc[1].min_gain = radio->soapy.rx[1].gain_min;
    adc[1].max_gain = radio->soapy.rx[1].gain_max;
    adc[1].gain = rx_gain_calibration;
    soapy_radio_sample_rate = radio->soapy.sample_rate;
    filter_board = NO_FILTER_BOARD;
    break;
  default:
    filter_board = ALEX;
    break;
  }
  switch (protocol) {
  case SOAPYSDR_PROTOCOL:
    RECEIVERS = 1;
    if (radio->soapy.rx_channels > 1) {
      RECEIVERS = 2;
    }
    PS_TX_FEEDBACK = RECEIVERS;
    PS_RX_FEEDBACK = RECEIVERS + 1;
    t_print("%s: setup %d receivers for SoapySDR\n", __func__, RECEIVERS);
    break;
  default:
    t_print("%s: default setup for 2 receivers\n", __func__);
    RECEIVERS = 2;
    PS_TX_FEEDBACK = (RECEIVERS);
    PS_RX_FEEDBACK = (RECEIVERS + 1);
    break;
  }
  receivers = RECEIVERS;
  radio_restore_state();
  radio_change_region(region);
  radio_create_visual();
  radio_reconfigure_screen();
#ifdef GPIO
  gpio_set_orion_options();
#endif
#ifdef TCI
  if (tci_enable) {
    if (launch_tci() != 0) {
      tci_enable = 0;
    }
  }
#endif
  if (rigctl_tcp_enable) {
    launch_tcp_rigctl();
  }
  for (int id = 0; id < MAX_SERIAL; id++) {
    //
    // If serial port is enabled but no success, clear "enable" flag
    //
    if (SerialPorts[id].enable) {
      SerialPorts[id].enable = launch_serial_rigctl(id);
    }
  }
  if (SerialPorts[MAX_SERIAL].enable) {
    SerialPorts[MAX_SERIAL].enable = launch_serial_ptt(MAX_SERIAL);
  }
#ifdef SOAPYSDR
  if (protocol == SOAPYSDR_PROTOCOL) {
    if (!have_lime) {
      t_print("%s: create %d SOAPY receiver(s)\n", __func__, RECEIVERS);
      //
      // LIME: do not start receivers before TX is running
      //       since this starts auto-calibration.
      //       Do not forget to do this below in the LIME case!
      //
      switch (RECEIVERS) {
      case 1:
        soapy_protocol_create_single_receiver(receiver[0]);
        break;
      case 2:
        soapy_protocol_create_dual_receiver(receiver[0], receiver[1]);
        break;
      default:
        t_print("%s:WARNING:SOAPY: can only create 1 or 2 receivers\n", __func__);
        break;
      }
    }
    if (transmitter != NULL) {
      t_print("%s: create SOAPY transmitter\n", __func__);
      soapy_protocol_create_transmitter(transmitter);
      soapy_protocol_set_tx_antenna(transmitter->antenna);
      //
      // LIME: set TX gain to 30 for the auto-calibration that takes place
      //       upon starting the transmitter
      //
      soapy_protocol_set_tx_gain(have_lime ? 30 : drive_min);
      soapy_protocol_set_tx_frequency();
      soapy_protocol_start_transmitter();
      if (have_lime) {
        // LIME: set TX gain to 0 to avoid  LO leak. The TX gain
        //       is set to the nominal drive upon RX/TX transistons,
        //       and reset to zero upon TX/RX transitions.
        soapy_protocol_set_tx_gain(drive_min);
      }
    }
    t_print("%s: start %d SOAPY receiver(s)\n", __func__, RECEIVERS);
    //
    // Start receivers, in the LIME case first create them
    //
    switch (RECEIVERS) {
    case 1:
      if (have_lime) { soapy_protocol_create_single_receiver(receiver[0]); }
      soapy_protocol_start_single_receiver(receiver[0]);
      break;
    case 2:
      if (have_lime) { soapy_protocol_create_dual_receiver(receiver[0], receiver[1]); }
      soapy_protocol_start_dual_receiver(receiver[0], receiver[1]);
      break;
    default:
      t_print("%s:WARNING:SOAPY: can only start 1 or 2 receivers\n", __func__);
      break;
    }
    //
    // Apply RX setting to the SOAPY receivers
    //
    for (int id = 0; id < RECEIVERS; id++) {
      const RECEIVER *rx = receiver[id];
      soapy_protocol_set_automatic_gain(id, adc[id].agc);
      soapy_protocol_set_rx_antenna(id, adc[id].antenna);
      soapy_protocol_set_rx_frequency(id);
      if (!adc[id].agc) { soapy_protocol_set_rx_gain(id); }
      if (vfo[id].ctun) {
        rx_set_frequency(rx, vfo[id].ctun_frequency);
      }
    }
  }  // protocol == SOAPYSDR
#endif
  gdk_window_set_cursor(gtk_widget_get_window(top_window), gdk_cursor_new(GDK_ARROW));
#ifdef MIDI
  for (int i = 0; i < n_midi_devices; i++) {
    if (midi_devices[i].active) {
      //
      // Normally the "active" flags marks a MIDI device that is up and running.
      // It is hi-jacked by the props file to indicate the device should be
      // opened, so we set it to zero. Upon successfull opening of the MIDI device,
      // it will be set again.
      //
      midi_devices[i].active = 0;
      register_midi_device(i);
    }
  }
#endif
  dxcluster_init();
  if (hpsdr_server) {
    create_hpsdr_server();
  }
  start_network_helper();
  if (open_test_menu) {
    test_menu(top_window);
  }
  mox_button(open_mox_button);
  if (transmitter != NULL && (protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL)) {
    radio_calc_drive_level(0);
    //
    // Switching PureSignal on/off with P2 stops/restarts
    // the protocol, so we do it here, after having
    // completely started the ratdio
    //
    tx_ps_onoff(transmitter, SET(transmitter->puresignal));
  }
  g_idle_add(ext_vfo_update, NULL);
  schedule_high_priority();
  //
  // DIVERSITY is restored from the props file without going through
  // radio_set_diversity(), so the auto-phasing analysis has to be kicked
  // off here for the case where both it and diversity were left enabled.
  //
  diversity_auto_restart();
  //
  // Now the radio is up and running. Connect "Radio" keyboard interceptor
  //
  g_signal_handler_disconnect(top_window, keypress_signal_id);
  keypress_signal_id = g_signal_connect(top_window, "key_press_event", G_CALLBACK(radio_keypress_cb), NULL);
  //
  // mark radio as "running"
  //
  radio_protocol_running = 1;
  //
  // Some diagnostics for the log file
  //
  if (have_rx_gain)      { t_print("%s:Radio has RF programmable gain\n", __func__); }
  if (have_rx_att)       { t_print("%s:Radio has RF step attenuator gain\n", __func__); }
  if (have_preamp)       { t_print("%s:Radio has RF HPSDR switchable preamp\n", __func__); }
  if (have_dither)       { t_print("%s:Radio has ADC HPSDR dither bit\n", __func__); }
  if (have_alex_att)     { t_print("%s:Radio has ALEX attenuator\n", __func__); }
  if (have_saturn_xdma)  { t_print("%s:Radio has XDMA-connected FPGA\n", __func__); }
  if (have_lime)         { t_print("%s:Radio is a Soapy LimeSDR\n", __func__); }
  if (have_pluto)        { t_print("%s:Radio is a Soapy AdalmPluto\n", __func__); }
  if (have_radioberry1)  { t_print("%s:Radio is a RadioBerry V1\n", __func__); }
  if (have_radioberry2)  { t_print("%s:Radio is a RadioBerry V2\n", __func__); }
  if (have_radioberry3)  { t_print("%s:Radio is a RadioBerry V3\n", __func__); }
  if (have_g2v1)         { t_print("%s:piHPSDR is running on a G2V1 compute module\n", __func__); }
  if (have_g2v2)         { t_print("%s:piHPSDR is running on a G2V2 compute module\n", __func__); }
}

int radio_client_change_receivers(gpointer data) {
  int r = GPOINTER_TO_INT(data);
  t_print("%s: from %d to %d\n", __func__, receivers, r);
  if (receivers == r) { return G_SOURCE_REMOVE; }
  switch (r) {
  case 1:
    receiver[1]->displaying = 0;
    gtk_container_remove(GTK_CONTAINER(fixed), receiver[1]->panel);
    receivers = 1;
    send_startstop_rxspectrum(cl_sock_tcp, 1, 0);
    break;
  case 2:
    gtk_fixed_put(GTK_FIXED(fixed), receiver[1]->panel, 0, 0);
    receivers = 2;
    send_startstop_rxspectrum(cl_sock_tcp, 1, 1);
    receiver[1]->displaying = 1;
    break;
  }
  radio_reconfigure_screen();
  rx_set_active(receiver[0]);
  return G_SOURCE_REMOVE;
}

void radio_change_receivers(int r) {
  ASSERT_SERVER();
  t_print("%s: from %d to %d\n", __func__, receivers, r);
  // The button in the radio menu will call this function even if the
  // number of receivers has not changed.
  if (receivers == r) { return; }  // This is always the case if RECEIVERS==1
  //
  // When changing the number of receivers, restart the
  // old protocol
  //
  if (!radio_is_remote) {
    if (protocol == ORIGINAL_PROTOCOL) {
      old_protocol_stop();
    }
  }
  switch (r) {
  case 1:
    receiver[1]->displaying = 0;
    rx_set_displaying(receiver[1]);
    gtk_container_remove(GTK_CONTAINER(fixed), receiver[1]->panel);
    receivers = 1;
    break;
  case 2:
    gtk_fixed_put(GTK_FIXED(fixed), receiver[1]->panel, 0, 0);
    receiver[1]->displaying = 1;
    rx_set_displaying(receiver[1]);
    receivers = 2;
    //
    // Make sure RX2 shares the sample rate  with RX1 when running P1.
    //
    if (protocol == ORIGINAL_PROTOCOL && receiver[1]->sample_rate != receiver[0]->sample_rate) {
      rx_change_sample_rate(receiver[1], receiver[0]->sample_rate);
    }
    break;
  }
  radio_reconfigure_screen();
  rx_set_active(receiver[0]);
  if (!radio_is_remote) {
    schedule_high_priority();
    if (protocol == ORIGINAL_PROTOCOL) {
      old_protocol_run();
    }
  }
}

void radio_change_sample_rate(int rate) {
  //
  // The radio menu calls this function even if the sample rate
  // has not changed. Do nothing in this case.
  //
  switch (protocol) {
  case ORIGINAL_PROTOCOL:
    if (receiver[0]->sample_rate != rate) {
      radio_protocol_stop();
      for (int i = 0; i < receivers; i++) {
        rx_change_sample_rate(receiver[i], rate);
      }
      rx_change_sample_rate(receiver[PS_RX_FEEDBACK], rate);
      old_protocol_set_mic_sample_rate(rate);
      radio_protocol_run();
      if (transmitter != NULL) {
        tx_ps_set_sample_rate(transmitter, rate);
      }
    }
    break;
  case SOAPYSDR_PROTOCOL:
    //
    // If there are two SOAPY receivers, we enforce that
    // they share the sample rate.
    //
    if (receiver[0]->sample_rate != rate) {
      radio_protocol_stop();
      for (int i = 0; i < receivers; i++) {
        rx_change_sample_rate(receiver[i], rate);
      }
      radio_protocol_run();
    }
    break;
  }
}

static void rxtx(int state) {
  //
  // My measurements on the timing within rxtx indicates that
  // the time spent in rxtx() dominated by the WDSP slew-downs.
  // In the RXTX transition, this is the call to rx_off() and
  // in the TXRX transitionb, this is the call to tx_off().
  // The slew-down time is set in the OpenChannel() calls, but
  // this is not a time in seconds but rather has to converted
  // to a number of samples that have to be delivered to the
  // channel before it is completely shut down.
  // In most cases, rxtx() takes about 30 +/- 10 msec.
  // If running duplex, RXTX is faster since there is no
  // receiver slew-down.
  //
  if (transmitter == NULL) {
    t_print("%s: WARNING: rxtx called but no transmitter!", __func__);
    return;
  }
  //
  // The diversity sample stream stops for the whole over, in duplex as
  // well, so tell the auto-phasing analysis - on both edges - that its
  // input has a hole in it. The weight in force is kept. See
  // diversity_auto_gap().
  //
  diversity_auto_gap();

  if (!radio_is_remote) {
    //
    // Abort any running Capture, Transmit, Replay
    //
    switch (capture_state) {
    case CAP_RECORDING:
      capture_state = CAP_RECORD_DONE;
      schedule_action(CAPTURE, PRESSED, 0);
      break;
    case CAP_XMIT:
      capture_state = CAP_XMIT_DONE;
      schedule_action(CAPTURE, PRESSED, 0);
      break;
    case CAP_REPLAY:
      capture_state = CAP_REPLAY_DONE;
      schedule_action(CAPTURE, PRESSED, 0);
      break;
    }
  }
  if (state) {
    //
    // Perform RX->TX transition
    //
    if (!radio_is_remote) {
      RECEIVER *rx_feedback = receiver[PS_RX_FEEDBACK];
      RECEIVER *tx_feedback = receiver[PS_TX_FEEDBACK];
      if (rx_feedback) { rx_feedback->samples = 0; }
      if (tx_feedback) { tx_feedback->samples = 0; }
      alex_forward_max = 0;
    }
    if (!duplex) {
      for (int i = 0; i < receivers; i++) {
        receiver[i]->displaying = 0;
        if (!radio_is_remote) {
          //
          // First, shuw down all receivers "without wait" so they can
          // slew down in parallel. Later, wait for all of them to
          // have the shutdown completed.
          // The idea here is that shutting down 2RX does not take
          // significantly longer than shutting down 1RX.
          //
          rx_off(receiver[i], 0);
          rx_set_displaying(receiver[i]);
        } else {
          send_startstop_rxspectrum(cl_sock_tcp, i, 0);
        }
        g_object_ref((gpointer)receiver[i]->panel);
        if (receiver[i]->panadapter != NULL) {
          g_object_ref((gpointer)receiver[i]->panadapter);
        }
        if (receiver[i]->waterfall != NULL) {
          g_object_ref((gpointer)receiver[i]->waterfall);
        }
        gtk_container_remove(GTK_CONTAINER(fixed), receiver[i]->panel);
      }
      //
      // Now wait for all receiver slew-downs to be completed
      //
      if (!radio_is_remote) {
        for (int i = 0; i < receivers; i++) {
          rx_off(receiver[i], 1);
        }
      }
    }
    if (transmitter->dialog) {
      gtk_widget_show_all(transmitter->dialog);
      if (transmitter->dialog_x != -1 && transmitter->dialog_y != -1) {
        gtk_window_move(GTK_WINDOW(transmitter->dialog), transmitter->dialog_x, transmitter->dialog_y);
      }
    } else {
      gtk_fixed_put(GTK_FIXED(fixed), transmitter->panel, transmitter->x, transmitter->y);
    }
    transmitter->displaying = 1;
    if (!radio_is_remote) {
      if (transmitter->puresignal) {
        tx_ps_mox(transmitter, 1);
      }
      tx_on(transmitter);
      tx_set_displaying(transmitter);
      if (protocol == SOAPYSDR_PROTOCOL) {
#ifdef SOAPYSDR
        soapy_protocol_rxtx(transmitter);
#endif
      }
    } else {
      send_startstop_txspectrum(cl_sock_tcp, 1);
    }
#ifdef DUMP_TX_DATA
    rxiq_count = 0;
#endif
  } else {
    //
    // Make a TX->RX transition
    //
    transmitter->displaying = 0;
    if (!radio_is_remote) {
#ifdef DUMP_TX_DATA
      static int snapshot = 0;
      snapshot++;
      char fname[32];
      snprintf(fname, sizeof(fname), "TXDUMP%d.iqdata", snapshot);
      FILE *fp = fopen(fname, "w");
      if (fp) {
        for (int i = 0; i < rxiq_count; i++) {
          fprintf(fp, "%8d  %20.15f  %20.15f\n", i, rxiqi[i], rxiqq[i]);
        }
        fclose(fp);
      }
#endif
      if (transmitter->puresignal) {
        tx_ps_mox(transmitter, 0);
      }
      tx_off(transmitter);
      tx_set_displaying(transmitter);
      if (protocol == SOAPYSDR_PROTOCOL) {
#ifdef SOAPYSDR
        soapy_protocol_txrx();
#endif
      }
    } else {
      send_startstop_txspectrum(cl_sock_tcp, 0);
    }
    if (transmitter->dialog) {
      gtk_window_get_position(GTK_WINDOW(transmitter->dialog), &transmitter->dialog_x, &transmitter->dialog_y);
      gtk_widget_hide(transmitter->dialog);
    } else {
      gtk_container_remove(GTK_CONTAINER(fixed), transmitter->panel);
    }
    if (!duplex) {
      int do_silence = 0;
      if (!radio_is_remote) {
        //
        // One might get a significant "tail" of the crosstalk at the TRX relay into the RX after TX/RX,
        // leading to AGC pumping. The problem is most severe if there is a carrier until the end of
        // the TX phase (TUNE, AM, FM), the problem much less severe for CW.
        // Having a long "silence" here makes the TX/RX turnaround a little bit slower.
        //
        // Note that for doing "TwoTone" the silence is built into tx_set_twotone().
        //
        switch (vfo_get_tx_mode()) {
        case modeCWU:
        case modeCWL:
          do_silence = 0; // leads to 16 ms "silence"
          break;
        default:
          do_silence = 5; // leads to 31 ms "silence"
          break;
        }
        if (transmitter->tune) { do_silence = 5; } // 31 ms "silence" for TUNEing in any mode
      }
      for (int i = 0; i < receivers; i++) {
        gtk_fixed_put(GTK_FIXED(fixed), receiver[i]->panel, receiver[i]->x, receiver[i]->y);
        receiver[i]->displaying = 1;
        if (!radio_is_remote) {
          rx_on(receiver[i]);
          rx_set_displaying(receiver[i]);
          //
          // There might be some left-over samples in the RX buffer that were filled in
          // *before* going TX, delete them
          //
          receiver[i]->samples = 0;
          if (do_silence) {
            receiver[i]->txrxmax = receiver[i]->sample_rate >> do_silence;
          } else {
            receiver[i]->txrxmax = 0;
          }
          receiver[i]->txrxcount = 0;
        } else {
          send_startstop_rxspectrum(cl_sock_tcp, i, 1);
        }
      }
    }
  }
#ifdef GPIO
  gpio_set_ptt(state);
#endif
}

void radio_set_ptt_delay(int delay) {
  ptt_delay = delay;
  if (radio_is_remote) {
    send_txmenu(cl_sock_tcp);
    return;
  }
  int txmode = vfo_get_tx_mode();
  RXTXprofile[txmode].tx.ptt_delay = delay;
  profiles_copy_rxtxprofile(txmode);
}

int radio_client_set_vox(gpointer data) {
  int state = GPOINTER_TO_INT(data);
  if (transmitter != NULL) {
    if (state != radio_is_transmitting()) {
      rxtx(state);
    }
    mox = 0;
    transmitter->tune = 0;
    g_idle_add(ext_vfo_update, NULL);
  }
  return G_SOURCE_REMOVE;
}

int radio_client_set_mox(gpointer data) {
  int state = GPOINTER_TO_INT(data);
  if (transmitter != NULL) {
    if (state != radio_is_transmitting()) {
      rxtx(state);
    }
    vox_cancel();  // remove time-out
    mox = state;
    transmitter->tune = 0;
    g_idle_add(ext_vfo_update, NULL);
  }
  return G_SOURCE_REMOVE;
}

int radio_client_set_twotone(gpointer data) {
  if (transmitter != NULL) {
    transmitter->twotone = GPOINTER_TO_INT(data);
  }
  return G_SOURCE_REMOVE;
}

int radio_client_set_txnoise(gpointer data) {
  if (transmitter != NULL) {
    transmitter->txnoise = GPOINTER_TO_INT(data);
  }
  return G_SOURCE_REMOVE;
}

int radio_client_set_tune(gpointer data) {
  int state = GPOINTER_TO_INT(data);
  if (transmitter != NULL) {
    if (state != transmitter->tune) {
      vox_cancel();
      if (mox) {
        rxtx(0);
        mox = 0;
      }
      rxtx(state);
      transmitter->tune = state;
    }
    g_idle_add(ext_vfo_update, NULL);
  }
  return G_SOURCE_REMOVE;
}

void radio_set_zoom(int id, int value) {
  if (id >= receivers) { return; }
  RECEIVER *rx = receiver[id];
  if (value > MAX_ZOOM) { value = MAX_ZOOM; }
  if (value < 1       ) { value = 1; }
  rx->zoom = value;
  rx_update_zoom(rx);
  g_idle_add(sliders_zoom, GINT_TO_POINTER(100 + id));
  if (diversity_enabled && receivers > 1) {
    int sid = 1 - id;
    rx = receiver[sid];
    rx->zoom = value;
    rx_update_zoom(rx);
  }
}

void radio_set_pan(int id, int value) {
  if (id >= receivers) { return; }
  RECEIVER *rx = receiver[id];
  if (value < -100) { value = -100; }
  if (value > 100) { value = 100; }
  rx->pan = value;
  rx_update_pan(rx);
  g_idle_add(sliders_pan, GINT_TO_POINTER(100 + id));
  if (diversity_enabled && receivers > 1) {
    int sid = 1 - id;
    rx = receiver[sid];
    rx->pan = value;
    rx_update_pan(rx);
  }
}

void radio_set_mox(int state) {
  if (radio_is_remote) {
    send_mox(cl_sock_tcp, state);
    return;
  }
  //
  // MOX change can be unsolicited.
  //
  if (remoteclient.running) {
    send_mox(remoteclient.sock_tcp, state);
  }
  if (transmitter == NULL) { return; }
  if (state && !TransmitAllowed()) {
    state = 0;
    tx_set_out_of_band(transmitter);
  }
  if (state && TxInhibit) { return; }
  //
  // - setting MOX (no matter in which direction) ends a pending VOX
  // - activating MOX while VOX is pending continues transmission
  // - deactivating MOX while VOX is pending makes a TX/RX transition
  //
  vox_cancel();
  if (!state) {
    tx_set_signal(transmitter, 0, 0, 0);
  }
  //
  // If MOX is activated while VOX is already pending,
  // then switch from VOX to MOX mode but no RX/TX
  // transition is necessary.
  //
  if (state != radio_is_transmitting()) {
    rxtx(state);
  }
  mox  = state;
  //vox  = 0;
  schedule_high_priority();
  schedule_receive_specific();
  g_idle_add(ext_vfo_update, NULL);
}

void radio_set_duplex(int state) {
  //
  // This can only be called from the GTK main thread.
  //
  if (transmitter == NULL || (state == duplex)) { return; }
  if (radio_is_remote) {
    send_duplex(cl_sock_tcp, state);
  }
  duplex = state;
  if (duplex) {
    // TX is in separate window, also in full-screen mode
    gtk_container_remove(GTK_CONTAINER(fixed), transmitter->panel);
    tx_reconfigure(transmitter, 4 * tx_dialog_width, tx_dialog_width,  tx_dialog_height);
    tx_create_dialog(transmitter);
  } else {
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(transmitter->dialog));
    gtk_container_remove(GTK_CONTAINER(content), transmitter->panel);
    gtk_widget_destroy(transmitter->dialog);
    transmitter->dialog = NULL;
    int width = display_width[display_size];
    tx_reconfigure(transmitter, width, width, rx_height);
  }
  g_idle_add(ext_vfo_update, NULL);
}

void radio_n2adr_oc_settings(void) {
  ASSERT_SERVER();
  //
  // set OC outputs for each band according to the N2ADR board requirements
  // unlike load_filters(), this can be executed outside the GTK queue
  //
  BAND *band;
  band = band_get_band(band160);
  band->OCrx = band->OCtx = 1;
  band = band_get_band(band80);
  band->OCrx = band->OCtx = 66;
  band = band_get_band(band60);
  band->OCrx = band->OCtx = 68;
  band = band_get_band(band40);
  band->OCrx = band->OCtx = 68;
  band = band_get_band(band30);
  band->OCrx = band->OCtx = 72;
  band = band_get_band(band20);
  band->OCrx = band->OCtx = 72;
  band = band_get_band(band17);
  band->OCrx = band->OCtx = 80;
  band = band_get_band(band15);
  band->OCrx = band->OCtx = 80;
  band = band_get_band(band12);
  band->OCrx = band->OCtx = 96;
  band = band_get_band(band10);
  band->OCrx = band->OCtx = 96;
  schedule_high_priority();
}

void radio_load_filters(int b) {
  filter_board = b;
  if (radio_is_remote) {
    send_filter_board(cl_sock_tcp, filter_board);
    return;
  }
  switch (filter_board) {
  case N2ADR:
    radio_n2adr_oc_settings();
    break;
  case ALEX:
  case APOLLO:
  case CHARLY25:
    // This is most likely not necessary here, but can do no harm
    radio_apply_band_settings(0, 0);
    break;
  case NO_FILTER_BOARD:
    break;
  default:
    break;
  }
  //
  // This switches between StepAttenuator slider and CHARLY25 ATT/Preamp checkboxes
  // when the filter board is switched to/from CHARLY25
  //
  g_idle_add(sliders_att_type_changed, NULL);
}

void radio_set_cw_speed(int val) {
  cw_keyer_speed = val;
  g_idle_add(sliders_wpm, NULL);
  keyer_update();
  if (!radio_is_remote) {
    schedule_transmit_specific();
  }
  g_idle_add(ext_vfo_update, NULL);
}

void radio_set_sidetone_freq(int val) {
  cw_keyer_sidetone_frequency = val;
  if (radio_is_remote) {
    send_sidetone_freq(cl_sock_tcp, cw_keyer_sidetone_frequency);
  } else {
    // changing the side tone frequency affects BFO frequency offsets
    rx_filter_changed(active_receiver);
    rx_set_offset(active_receiver);
    schedule_transmit_specific();
  }
  g_idle_add(ext_vfo_update, NULL);
}

void radio_calc_div_params(void) {
  //
  // Calculate the Cosine and Sine values
  // corresponding to the current values
  // of the DIVERSITY gain and phase
  //
  double amplitude, arg;
  amplitude = pow(10.0, 0.05 * man_div_gain);
  arg = man_div_phase * 0.017453292519943295769236907684886; // Pi/180
  man_div_cos = amplitude * cos(arg);
  man_div_sin = amplitude * sin(arg);
}

void radio_set_diversity_gain(double val) {
  if (val < -27.0) { val = -27.0; }
  if (val >  27.0) { val =  27.0; }
  man_div_gain = val;
  if (!suppress_popup_sliders) {
    g_idle_add(sliders_diversity_gain, NULL);
  }
  if (radio_is_remote) {
    send_diversity(cl_sock_tcp, diversity_enabled, man_div_gain, man_div_phase);
    return;
  }
  radio_calc_div_params();
}

void radio_set_diversity_phase(double value) {
  while (value >  180.0) { value -= 360.0; }
  while (value < -180.0) { value += 360.0; }
  man_div_phase = value;
  if (!suppress_popup_sliders) {
    g_idle_add(sliders_diversity_phase, NULL);
  }
  if (radio_is_remote) {
    send_diversity(cl_sock_tcp, diversity_enabled, man_div_gain, man_div_phase);
    return;
  }
  radio_calc_div_params();
}

void radio_set_diversity(int state) {
  //
  // Switching diversity off or on is one of the two things that release
  // Hold; the other is the operator's own Hold button. Only on a real
  // change of state: a client's manual gain and phase arrive by this same
  // path with the state unchanged. On a client this only clears the local
  // copy so the button follows at once - the radio does the real release
  // when the command arrives.
  //
  const int toggled = (state != diversity_enabled);

  if (radio_is_remote) {
    if (toggled) { div_auto_hold = 0; }

    send_diversity(cl_sock_tcp, state, man_div_gain, man_div_phase);
  } else {
    if (toggled) { diversity_auto_set_hold(0); }

    //
    // If we have only one receiver, then changing diversity
    // changes the number of HPSR receivers so we restart the
    // original protocol
    //
    if (protocol == ORIGINAL_PROTOCOL && receivers == 1) {
      old_protocol_stop();
    }
    diversity_enabled = state;
    if (protocol == ORIGINAL_PROTOCOL && receivers == 1) {
      old_protocol_run();
    }
    //
    // In principle we should go to RX1 mode when running DIVERSITY.
    // However, it might be useful to see both signals, but then
    // the pandapters must have like sample rate, zoom, pan.
    // Enforce RX2 running the same sample rate as RX1
    //
    if (protocol == NEW_PROTOCOL && receivers == 2 && diversity_enabled) {
      rx_change_sample_rate(receiver[1], receiver[0]->sample_rate);
    }
    //
    // Make RX1 active, and copy Zoom/Pan from RX1 to RX2
    //
    if (diversity_enabled && active_receiver->id != 0) {
      suppress_popup_sliders++;
      rx_set_active(receiver[0]);
      radio_set_zoom(1, receiver[0]->zoom);
      radio_set_pan(1, receiver[0]->pan);
      suppress_popup_sliders--;
    }
    schedule_high_priority();
    schedule_receive_specific();
    radio_calc_div_params();

    //
    // diversity_enabled was already set to state at the top of this block,
    // which is what diversity_auto_start() keys off.
    //
    if (state) {
      diversity_auto_start();
    } else {
      diversity_auto_stop();
    }

  }
  diversity_enabled = state;
  g_idle_add(ext_vfo_update, NULL);
}

void radio_set_txnoise(TRANSMITTER *tx, int state) {
  if (radio_is_remote) {
    send_txnoise(cl_sock_tcp, state);
    return;
  }
  tx_set_signal(tx, 0, state, 0);
  g_idle_add(ext_vfo_update, NULL);
}

void radio_set_twotone(TRANSMITTER *tx, int state) {
  if (radio_is_remote) {
    send_twotone(cl_sock_tcp, state);
    return;
  }
  tx_set_signal(tx, 0, 0, state);
  g_idle_add(ext_vfo_update, NULL);
}

void radio_toggle_tune(void) {
  if (radio_is_remote) {
    send_toggle_tune(cl_sock_tcp);
    return;
  }
  if (transmitter != NULL) {
    radio_set_tune(!transmitter->tune);
    g_idle_add(ext_vfo_update, NULL);
  }
}

void radio_set_tune(int state) {
  if (radio_is_remote) {
    send_tune(cl_sock_tcp, state);
    return;
  }
  if (transmitter == NULL) { return; }
  if (state && TxInhibit) { return; }
  if (state && !TransmitAllowed()) {
    state = 0;
    tx_set_out_of_band(transmitter);
  }
  // if state==tune, this function is a no-op
  if (transmitter->tune == state) {
    return;
  }
  if (state) {
    //
    // Ron has reported that TX underruns occur if TUNEing with
    // compressor or CFC engaged, and that this can be
    // suppressed by either turning off the phase rotator or
    // by *NOT* silencing the TX audio samples while TUNEing.
    //
    // Experimentally, this means the phase rotator may make
    // funny things when it sees only zero samples.
    //
    // A clean solution is to disable compressor/CFC temporarily
    // while TUNEing.
    //
    int save_cfc  = transmitter->cfc;
    int save_cmpr = transmitter->compressor;
    transmitter->cfc = 0;
    transmitter->compressor = 0;
    tx_set_compressor(transmitter);
    //
    // Keep previous state in transmitter data, so we just need
    // call tx_set_compressor when TUNEing ends.
    //
    transmitter->cfc = save_cfc;
    transmitter->compressor = save_cmpr;
    if (transmitter->puresignal && ! transmitter->ps_oneshot) {
      //
      // DL1YCF:
      // Some users have reported that especially when having
      // very long (10 hours) operating times with PS, hitting
      // the "TUNE" button makes the PS algorithm crazy, such that
      // it produces a very broad line spectrum. Experimentally, it
      // has been observed that this can be avoided by hitting
      // "Off" in the PS menu before hitting "TUNE", and hitting
      // "Restart" in the PS menu when tuning is complete.
      //
      // It is therefore suggested to to so implicitly when PS
      // is enabled.
      // Added April 2024: if in "OneShot" mode, this is probably
      //                   not necessary and the PS reset also
      //                   most likely not wanted here
      //
      // So before start tuning: Reset PS engine
      //
      tx_ps_reset(transmitter);
      usleep(50000);
    }
    if (full_tune) {
      if (OCfull_tune_time != 0) {
        struct timeval te;
        gettimeofday(&te, NULL);
        tune_timeout = (te.tv_sec * 1000LL + te.tv_usec / 1000) + (long long)OCfull_tune_time;
      }
    }
    if (memory_tune) {
      if (OCmemory_tune_time != 0) {
        struct timeval te;
        gettimeofday(&te, NULL);
        tune_timeout = (te.tv_sec * 1000LL + te.tv_usec / 1000) + (long long)OCmemory_tune_time;
      }
    }
    radio_calc_drive_level(1);
    tx_set_signal(transmitter, 1, 0, 0);
  } else {
    tx_set_signal(transmitter, 0, 0, 0);
    if (transmitter->puresignal && !transmitter->ps_oneshot) {
      //
      // DL1YCF:
      // If we have done a "PS reset" when we started tuning,
      // resume PS engine now.
      //
      tx_ps_resume(transmitter);
    }
    tx_set_compressor(transmitter);
    radio_calc_drive_level(0);
  }
  schedule_high_priority();
  schedule_transmit_specific();
  schedule_receive_specific();
  g_idle_add(ext_vfo_update, NULL);
}

//int radio_is_transmitting(void) {
//  return mox;; // | vox;
//}

double radio_get_drive(void) {
  if (transmitter != NULL) {
    return transmitter->drive;
  } else {
    return 0.0;
  }
}

static int calcLevel(double d) {
  int level = 0;
  int v = vfo_get_tx_vfo();
  const BAND *band = band_get_band(vfo[v].band);
  double target_dbm = 10.0 * log10(d * 1000.0);
  double gbb = band->pa_calibration;
  target_dbm -= gbb;
  double target_volts = sqrt(pow(10, target_dbm * 0.1) * 0.05);
  double volts = min((target_volts / 0.8), 1.0);
  double actual_volts = volts * (1.0 / 0.98);
  if (actual_volts < 0.0) {
    actual_volts = 0.0;
  } else if (actual_volts > 1.0) {
    actual_volts = 1.0;
  }
  level = (int)(actual_volts * 255.0);
  return level;
}

void radio_calc_drive_level(int tune) {
  int level;
  if (transmitter == NULL) { return; }
  if (tune && !transmitter->tune_use_drive) {
    level = calcLevel(transmitter->tune_drive);
  } else {
    level = calcLevel(transmitter->drive);
  }
  //
  // For most of the radios, just copy the "level" and switch off scaling
  //
  transmitter->do_scale = 0;
  transmitter->drive_level = level;
  //
  // For the original Penelope transmitter, the drive level has no effect. Instead, the TX IQ
  // samples must be scaled.
  // The HermesLite-II needs a combination of hardware attenuation and TX IQ scaling.
  // The inverse of the scale factor is needed to reverse the scaling for the TX DAC feedback
  // samples used in the PureSignal case.
  //
  // The constants have been rounded off so the drive_scale is slightly (0.01%) smaller then needed
  // so we have to reduce the inverse a little bit to avoid overflows.
  //
  if ((device == NEW_DEVICE_ATLAS || device == DEVICE_OZY || device == DEVICE_METIS) && atlas_penelope == 1) {
    transmitter->drive_scale = level * 0.0039215;
    transmitter->drive_level = 255;
    transmitter->drive_iscal = 0.9999 / transmitter->drive_scale;
    transmitter->do_scale = 1;
  }
  if (device == DEVICE_HERMES_LITE2 || device == NEW_DEVICE_HERMES_LITE2) {
    //
    // Calculate a combination of TX attenuation (values from -7.5 to 0 dB are encoded as 0, 16, 32, ..., 240)
    // and a TX IQ scaling. If level is above 107, the scale factor will be between 0.94 and 1.00, but if
    // level is smaller than 107 it may adopt any value between 0.0 and 1.0
    //
    double d = level;
    if (level > 240) {
      transmitter->drive_level = 240;                     //  0.0 dB hardware ATT
      transmitter->drive_scale = d * 0.0039215;
    } else if (level > 227) {
      transmitter->drive_level = 224;                     // -0.5 dB hardware ATT
      transmitter->drive_scale = d * 0.0041539;
    } else if (level > 214) {
      transmitter->drive_level = 208;                     // -1.0 dB hardware ATT
      transmitter->drive_scale = d * 0.0044000;
    } else if (level > 202) {
      transmitter->drive_level = 192;
      transmitter->drive_scale = d * 0.0046607;
    } else if (level > 191) {
      transmitter->drive_level = 176;
      transmitter->drive_scale = d * 0.0049369;
    } else if (level > 180) {
      transmitter->drive_level = 160;
      transmitter->drive_scale = d * 0.0052295;
    } else if (level > 170) {
      transmitter->drive_level = 144;
      transmitter->drive_scale = d * 0.0055393;
    } else if (level > 160) {
      transmitter->drive_level = 128;
      transmitter->drive_scale = d * 0.0058675;
    } else if (level > 151) {
      transmitter->drive_level = 112;
      transmitter->drive_scale = d * 0.0062152;
    } else if (level > 143) {
      transmitter->drive_level = 96;
      transmitter->drive_scale = d * 0.0065835;
    } else if (level > 135) {
      transmitter->drive_level = 80;
      transmitter->drive_scale = d * 0.0069736;
    } else if (level > 127) {
      transmitter->drive_level = 64;
      transmitter->drive_scale = d * 0.0073868;
    } else if (level > 120) {
      transmitter->drive_level = 48;
      transmitter->drive_scale = d * 0.0078245;
    } else if (level > 113) {
      transmitter->drive_level = 32;
      transmitter->drive_scale = d * 0.0082881;
    } else if (level > 107) {
      transmitter->drive_level = 16;
      transmitter->drive_scale = d * 0.0087793;
    } else {
      transmitter->drive_level = 0;
      transmitter->drive_scale = d * 0.0092995;    // can be between 0.0 and 0.995
    }
    transmitter->drive_iscal = 0.9999 / transmitter->drive_scale;
    transmitter->do_scale = 1;
  }
  schedule_high_priority();
}

void radio_set_rf_gain(int id, double value) {
  if (id >= receivers || !have_rx_gain) { return; }
  int rxadc = receiver[id]->adc;
  adc[rxadc].gain = value;
  adc[rxadc].attenuation = 0.0;
  g_idle_add(sliders_rf_gain, GINT_TO_POINTER(100 * suppress_popup_sliders + rxadc));
  if (radio_is_remote) {
    send_rfgain(cl_sock_tcp, id, adc[rxadc].gain);
    return;
  }
  if (protocol == SOAPYSDR_PROTOCOL) {
#ifdef SOAPYSDR
    soapy_protocol_set_rx_gain(id);
#endif
  }
  //
  // If this is RX1, store value "by the band"
  //
  if (id == 0) {
    BAND *band = band_get_band(vfo[id].band);
    band->RFgain = value;
  }
}

void radio_set_squelch_enable(int id, int enable) {
  if (id >= receivers) { return; }
  RECEIVER *rx = receiver[id];
  rx->squelch_enable = enable;
  rx_set_squelch(rx);
  g_idle_add(sliders_squelch, GINT_TO_POINTER(100 * suppress_popup_sliders + id));
}

void radio_set_squelch(int id, double value) {
  //
  // automatically enable/disable squelch if squelch value changed
  // you can still enable/disable squelch via the check-box, but
  // as soon the slider is moved squelch is enabled/disabled
  // depending on the "new" squelch value
  //
  if (id >= receivers) { return; }
  RECEIVER *rx = receiver[id];
  rx->squelch = value;
  rx->squelch_enable = (rx->squelch > 0.5);
  rx_set_squelch(rx);
  g_idle_add(sliders_squelch, GINT_TO_POINTER(100 * suppress_popup_sliders + rx->id));
}

void radio_set_linein_gain(double value) {
  linein_gain = value;
  if (radio_is_remote) {
    send_txmenu(cl_sock_tcp);
  } else {
    schedule_high_priority();
  }
  g_idle_add(sliders_linein_gain, GINT_TO_POINTER(100 * suppress_popup_sliders));
}

void radio_set_mic_gain(double value) {
  if (transmitter != NULL) {
    transmitter->mic_gain = value;
    tx_set_mic_gain(transmitter);
  }
  g_idle_add(sliders_mic_gain, GINT_TO_POINTER(100 * suppress_popup_sliders));
}

void radio_set_af_gain(int id, double value) {
  if (id >= receivers) { return; }
  RECEIVER *rx = receiver[id];
  rx->volume = value;
  rx_set_af_gain(rx);
  g_idle_add(sliders_af_gain, GINT_TO_POINTER(100 * suppress_popup_sliders + id));
}

void radio_set_agc_gain(int id, double value) {
  if (id >= receivers) { return; }
  if (receiver[id]->agc_automatic_gain) { return; }
  receiver[id]->agc_gain = value;
  rx_set_agc(receiver[id]);
  g_idle_add(sliders_agc_gain, GINT_TO_POINTER(100 * suppress_popup_sliders + id));
  //
  // If this is RX1, store value "by the band" unless AGC mode is FIXED
  //
  if (id == 0 && receiver[id]->agc != AGC_FIXED) {
    BAND *band = band_get_band(vfo[id].band);
    band->AGCgain = value;
  }
}

void radio_set_c25_att(int id, int val) {
  //
  // The CHARLY25 board has two preamps with 18dB each,
  // and two attenuators with 12 and 24 dB.
  // These are controlled with the preamp, dither, and alex_attenuation
  // settings stored in RX1.
  // Here we set these variables according to the desired overall
  // attenuation/amplification (in dB) "val".
  //
  // For CHARLY25, RX1->adc == 0 and RX2 -->adc == 1.
  //
  if (filter_board != CHARLY25) { return; }
  if (id == 0) {
    switch (val) {
    case -36:
      adc[0].alex_attenuation = 3;
      adc[0].preamp = 0;
      adc[0].dither = 0;
      break;
    case -24:
      adc[0].alex_attenuation = 2;
      adc[0].preamp = 0;
      adc[0].dither = 0;
      break;
    case -12:
      adc[0].alex_attenuation = 1;
      adc[0].preamp = 0;
      adc[0].dither = 0;
      break;
    case 0:
    default:
      adc[0].alex_attenuation = 0;
      adc[0].preamp = 0;
      adc[0].dither = 0;
      break;
    case 18:
      adc[0].alex_attenuation = 0;
      adc[0].preamp = 1;
      adc[0].dither = 0;
      break;
    case 36:
      adc[0].alex_attenuation = 0;
      adc[0].preamp = 1;
      adc[0].dither = 1;
      break;
    }
  }
  g_idle_add(sliders_c25_att, GINT_TO_POINTER(100 + id));
}

void radio_set_dither(int id, int value) {
  if (id >= receivers) { return; }
  int rxadc = receiver[id]->adc;
  adc[rxadc].dither = value;
  if (radio_is_remote) {
    send_rxmenu(cl_sock_tcp, rxadc);
    return;
  }
  schedule_receive_specific();
}

void radio_set_random(int id, int value) {
  if (id >= receivers) { return; }
  int rxadc = receiver[id]->adc;
  adc[rxadc].random = value;
  if (radio_is_remote) {
    send_rxmenu(cl_sock_tcp, rxadc);
    return;
  }
  schedule_receive_specific();
}

void radio_toggle_preamp(int id) {
  if (id >= receivers) { return; }
  int rxadc = receiver[id]->adc;
  radio_set_preamp(id, NOT(adc[rxadc].preamp));
}

void radio_set_preamp(int id, int value) {
  if (id >= receivers) { return; }
  if (!have_preamp) { return; }
  int rxadc = receiver[id]->adc;
  adc[rxadc].preamp = value;
  if (radio_is_remote) {
    send_rxmenu(cl_sock_tcp, id);
    return;
  }
  //
  // If this is RX1, store value "by the band"
  //
  if (id == 0) {
    BAND *band = band_get_band(vfo[id].band);
    band->preamp = value;
  }
}

void radio_set_panhigh(int id, int value) {
  if (id < receivers) {
    receiver[id]->panadapter_high = value;
  }
  //
  // If this is RX1, store value "by the band"
  //
  if (id == 0) {
    BAND *band = band_get_band(vfo[id].band);
    band->panhigh = value;
  }
}

void radio_set_panlow(int id, int value) {
  if (id < receivers) {
    receiver[id]->panadapter_low = value;
  }
  //
  // If this is RX1, store value "by the band"
  //
  if (id == 0) {
    BAND *band = band_get_band(vfo[id].band);
    band->panlow = value;
  }
  g_idle_add(sliders_panlow, NULL);
}

void radio_set_panstep(int id, int value) {
  if (id < receivers) {
    receiver[id]->panadapter_step = value;
  }
  //
  // If this is RX1, store value "by the band"
  //
  if (id == 0) {
    BAND *band = band_get_band(vfo[id].band);
    band->panstep = value;
  }
}

//
// The step attenuator of one ADC, addressed by ADC rather than by
// receiver. This is the only way to reach ADC2 while DIVERSITY is
// running, since the loop makes RX1 the active receiver and every other
// path resolves the ADC through it.
//
// A change here moves the relative gain between the two arms, so it is
// handed to the diversity loop, which feeds it forward into the weight
// and restarts its statistics.
//
void radio_set_adc_attenuation(int rxadc, int value) {
  if (rxadc < 0 || rxadc >= n_adc || !have_rx_att) { return; }

  if (value <  0) { value =  0; }
  if (value > 31) { value = 31; }

  const int delta = value - adc[rxadc].attenuation;

  if (delta != 0 && diversity_enabled) {
    //
    // Called before the new value is in place: the loop is told by how
    // much the arm moved, not where it ended up.
    //
    diversity_auto_att_changed(rxadc, delta);
  }

  adc[rxadc].attenuation = value;
  adc[rxadc].gain = 0.0;
  g_idle_add(sliders_attenuation, GINT_TO_POINTER(100 * suppress_popup_sliders + rxadc));

  if (radio_is_remote) {
    send_adc_attenuation(cl_sock_tcp, rxadc, value);
    return;
  }

  schedule_high_priority();
}

void radio_set_attenuation(int id, int value) {
  if (id >= receivers || !have_rx_att) { return; }
  int rxadc = receiver[id]->adc;

  if (radio_is_remote) {
    adc[rxadc].attenuation = value;
    adc[rxadc].gain = 0.0;
    g_idle_add(sliders_attenuation, GINT_TO_POINTER(100 * suppress_popup_sliders + rxadc));
    send_attenuation(cl_sock_tcp, id, value);
    return;
  }

  //
  // If this is RX1, store value "by the band"
  //
  if (id == 0) {
    BAND *band = band_get_band(vfo[id].band);
    band->attenuation = value;
  }

  //
  // The ADC-indexed setter does the rest, so that an attenuator moved
  // from the slider, an encoder or CAT is fed forward into the diversity
  // weight exactly as one moved from the diversity menu is.
  //
  radio_set_adc_attenuation(rxadc, value);
}

void radio_set_drive(double value) {
  if (transmitter == NULL) { return; }
  int txmode = vfo_get_tx_mode();
  if (txmode == modeDIGU || txmode == modeDIGL) {
    if (value > drive_digi_max) { value = drive_digi_max; }
  }
  transmitter->drive = value;
  g_idle_add(sliders_drive, GINT_TO_POINTER(100 * suppress_popup_sliders));
  if (radio_is_remote) {
    send_drive(cl_sock_tcp, value);
    return;
  }
  switch (protocol) {
  case ORIGINAL_PROTOCOL:
  case NEW_PROTOCOL:
    radio_calc_drive_level(0);
    break;
  case SOAPYSDR_PROTOCOL:
#ifdef SOAPYSDR
    //
    // Do not change TX drive if not transmitting since the
    // TX gain should be kept at zero if not transmitting.
    // The TX gain is set on next RX/TX transition in
    // soapy_protocol_rxtx()
    //
    if (radio_is_transmitting()) {
      soapy_protocol_set_tx_gain(transmitter->drive);
    }
#endif
    break;
  }
}

void radio_set_satmode(int mode) {
  if (radio_is_remote) {
    send_sat(cl_sock_tcp, mode);
    return;
  }
  sat_mode = mode;
}

void radio_apply_band_settings(int flag, int id) {
  ASSERT_SERVER();
  //
  // This applies settings stored with the current BAND for
  // the VFO of receiver #id, and the transmitter
  //
  // flag == 0: RX Antenna, TX Antenna, PA dis/enable status, TX drive level
  // flag == 1: in addition, preamp/dither/attenuation/gain/AGCgain status
  //
  // flag is nonzero if called from a "real" band change
  //
  suppress_popup_sliders++;
  int rxadc = 0;
  if (id < receivers) {
    rxadc = receiver[id]->adc;
  }
  const BAND *rxband = band_get_band(vfo[id].band);
  if (protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL) {
    adc[rxadc].antenna = rxband->RxAntenna;
    if (transmitter != NULL) {
      const BAND *txband = band_get_band(vfo[vfo_get_tx_vfo()].band);
      transmitter->antenna = txband->TxAntenna;
      radio_calc_drive_level(0);
    }
    if (flag) {
      adc[rxadc].preamp = rxband->preamp;
      adc[rxadc].dither = rxband->dither;
      if (filter_board == ALEX && rxadc == 0) {
        adc[rxadc].alex_attenuation = rxband->alexAttenuation;
      }
    }
  }
  if (flag) {
    if (filter_board == CHARLY25) {
      radio_set_c25_att(0, -12 * rxband->alexAttenuation + 18 * (rxband->preamp + rxband->dither));
    } else {
      radio_set_attenuation(id, rxband->attenuation);
      radio_set_rf_gain(id, rxband->RFgain);
    }
    radio_set_panhigh(id, rxband->panhigh);
    radio_set_panlow(id, rxband->panlow);
    radio_set_panstep(id, rxband->panstep);
    //
    // Never "move the AGC slider" if the AGC mode is FIXED
    //
    if (id < receivers && receiver[id]->agc != AGC_FIXED) {
      radio_set_agc_gain(id, rxband->AGCgain);
    }
  }
  schedule_high_priority();         // possibly update RX/TX antennas, OC settings, ...
  schedule_receive_specific();      // possibly update dither
  schedule_general();               // possibly update PA disable
  suppress_popup_sliders--;
}

void radio_tx_vfo_changed(void) {
  //
  // When changing the active receiver or changing the split status,
  // the VFO that controls the transmitter may flip between VFOA/VFOB.
  // In these cases, we have to update the TX mode,
  // and re-calculate the drive level from the band-specific PA calibration
  // values. For SOAPY, the only thing to do is the update the TX mode.
  //
  // Note each time radio_tx_vfo_changed() is called, band settings must
  // be applied as well.
  //
  if (transmitter != NULL) {
    tx_set_mode(transmitter, vfo_get_tx_mode());
    radio_calc_drive_level(0);
  }
  schedule_high_priority();         // possibly update RX/TX antennas
  schedule_transmit_specific();     // possibly un-set "CW mode"
  schedule_general();               // possibly update PA disable
}

void radio_set_alex_attenuation(int v) {
  if (!have_alex_att || filter_board != ALEX) { return; }
  //
  // Change the value of the ALEX attenuator. Store it
  // in the "band" data structure of the current band (this is obsolete)
  //
  if (protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL) {
    //
    // Store new value of the step attenuator in band data structure
    // (v can be 0,1,2,3)
    //
    BAND *band = band_get_band(vfo[VFO_A].band);
    band->alexAttenuation = v;
    adc[0].alex_attenuation = v;
  }
  if (radio_is_remote)  {
    send_rxmenu(cl_sock_tcp, 0);
    return;
  }
  schedule_high_priority();
}

void radio_set_anan10E(int new) {
  ASSERT_SERVER();
  radio_protocol_stop();
  usleep(200000);
  anan10E = new;
  radio_protocol_run();
}

void radio_split_toggle(void) {
  radio_set_split(!split);
}

void radio_set_split(int val) {
  //
  // "split" *must only* be set through this interface,
  // since it may change the TX band and thus requires
  // radio_tx_vfo_changed() and apply band settings.
  //
  if (transmitter != NULL) {
    split = val;
    if (radio_is_remote) {
      send_split(cl_sock_tcp, val);
    } else {
      radio_tx_vfo_changed();
      radio_apply_band_settings(0, 0);
    }
    g_idle_add(ext_vfo_update, NULL);
  }
}

static void radio_restore_state(void) {
  t_print("%s: path=%s\n", __func__, property_path);
  g_mutex_lock(&property_mutex);
  loadProperties(property_path);
  //
  // For consistency, all variables should get default values HERE,
  // but this is too much for the moment.
  //
  // Variables local to the client in client/server operation:
  // These variables are NOT initialised from the server, and are
  // NOT sent to the server if they change. Their values can be
  // different on the client and the server and apply locally.
  //
  GetPropI0("WindowPositionX",                               window_x_pos);
  GetPropI0("WindowPositionY",                               window_y_pos);
  GetPropI0("slider_rows",                                   slider_rows);
  GetPropI0("toolbar_rows",                                  toolbar_rows);
  GetPropI0("display_width",                                 display_width[1]);
  GetPropI0("display_height",                                display_height[1]);
  GetPropI0("rx_stack_horizontal",                           rx_stack_horizontal);
  GetPropI0("display_size",                                  display_size);
  GetPropI0("optimize_touchscreen",                          optimize_for_touchscreen);
  GetPropI0("smeter3dB",                                     smeter3dB);
  GetPropI0("active_theme_index",                            active_theme_index);
  GetPropI0("gtk_dark_theme",                                gtk_dark_theme);
  GetPropI0("which_css_font",                                which_css_font);
  GetPropI0("vfo_encoder_divisor",                           vfo_encoder_divisor);
  GetPropI0("vfo_snap",                                      vfo_snap);
  GetPropI0("pan_vertical_drag_enable",                      pan_vertical_drag_enable);
  GetPropI0("mute_rx_while_transmitting",                    mute_rx_while_transmitting);
  GetPropI0("meter_type",                                    meter_type);
  GetPropI0("extended_meter",                                extended_meter);
  GetPropI0("vox_enabled",                                   vox_enabled);
  GetPropF0("vox_threshold",                                 vox_threshold);
  GetPropF0("vox_hang",                                      vox_hang);
  GetPropI0("radio.hpsdr_server",                            hpsdr_server);
  GetPropI0("radio.server_stops_protocol",                   server_stops_protocol);
  GetPropS0("radio.hpsdr_pwd",                               hpsdr_pwd);
  GetPropI0("radio.hpsdr_server.listen_port",                listen_port);
  GetPropI0("radio.server_duckdns",                          server_duckdns);
  GetPropS0("radio.duckdns_host",                            duckdns_host);
  GetPropS0("radio.duckdns_token",                           duckdns_token);
  GetPropI0("radio.server_port_fwd",                         server_port_fwd);
#ifdef TCI
  GetPropI0("tci_enable",                                    tci_enable);
  GetPropI0("tci_port",                                      tci_port);
#endif
  GetPropI0("cw_keys_reversed",                              cw_keys_reversed);
  GetPropI0("cw_keyer_speed",                                cw_keyer_speed);
  GetPropI0("cw_keyer_mode",                                 cw_keyer_mode);
  GetPropI0("cw_keyer_weight",                               cw_keyer_weight);
  GetPropI0("cw_keyer_spacing",                              cw_keyer_spacing);
  GetPropI0("cw_keyer_internal",                             cw_keyer_internal);
  GetPropI0("cw_keyer_sidetone_volume",                      cw_keyer_sidetone_volume);
  GetPropI0("cw_keyer_ptt_delay",                            cw_keyer_ptt_delay);
  GetPropI0("cw_keyer_hang_time",                            cw_keyer_hang_time);
  GetPropI0("cw_breakin",                                    cw_breakin);
  //
  // Client/Server: these are handled on the client or not handled at all.
  // For some controllers with audio codecs, some of these variable may
  // affect the behaviour of the controller
  //
  GetPropI0("mic_ptt_enabled",                               orion_mic_ptt_enabled);
  GetPropI0("mic_bias_enabled",                              orion_mic_bias_enabled);
  GetPropI0("mic_ptt_tip_bias_ring",                         orion_mic_ptt_tip);
  GetPropI0("mic_input_xlr",                                 g2_mic_input_xlr);
  GetPropI0("mic_boost",                                     mic_boost);
  GetPropI0("mic_linein",                                    mic_linein);
  GetPropF0("linein_gain",                                   linein_gain);
  GetPropI0("mute_spkr_amp",                                 mute_spkr_amp);
  GetPropI0("mute_spkr_xmit",                                mute_spkr_xmit);
  GetPropI0("open_mox_button",                               open_mox_button);
  if (!radio_is_remote) {
    //
    // These variables are sent from the server to the client upon connection,
    // and are sent back to the server if they have been changed
    //
    GetPropI0("enable_auto_tune",                            enable_auto_tune);
    GetPropI0("enable_tx_inhibit",                           enable_tx_inhibit);
    GetPropI0("radio_sample_rate",                           soapy_radio_sample_rate);
    GetPropI0("diversity_auto_mode",                         div_auto_mode);
    GetPropI0("diversity_enabled",                           diversity_enabled);
    GetPropF0("diversity_gain",                              man_div_gain);
    GetPropF0("diversity_phase",                             man_div_phase);
    GetPropF0("diversity_cos",                               man_div_cos);
    GetPropF0("diversity_sin",                               man_div_sin);
    GetPropI0("new_pa_board",                                new_pa_board);
    GetPropI0("region",                                      region);
    GetPropI0("atlas_penelope",                              atlas_penelope);
    GetPropI0("atlas_clock_source_10mhz",                    atlas_clock_source_10mhz);
    GetPropI0("atlas_clock_source_128mhz",                   atlas_clock_source_128mhz);
    GetPropI0("atlas_mic_source",                            atlas_mic_source);
    GetPropI0("atlas_janus",                                 atlas_janus);
    GetPropI0("hl2_audio_codec",                             hl2_audio_codec);
    GetPropI0("hl2_cl1_input",                               hl2_cl1_input);
    GetPropI0("hl2_ah4_atu",                                 hl2_ah4_atu);
    GetPropI0("anan10E",                                     anan10E);
    GetPropI0("tx_out_of_band",                              tx_out_of_band_allowed);
    GetPropI0("filter_board",                                filter_board);
    GetPropI0("pa_enabled",                                  pa_enabled);
    GetPropI0("pa_power",                                    pa_power);
    GetPropI0("cw_keyer_sidetone_frequency",                 cw_keyer_sidetone_frequency);
    GetPropI0("OCtune",                                      OCtune);
    GetPropI0("OCfull_tune_time",                            OCfull_tune_time);
    GetPropI0("OCmemory_tune_time",                          OCmemory_tune_time);
    GetPropI0("calibration",                                 frequency_calibration);
    GetPropI0("receivers",                                   receivers);
    GetPropI0("iqswap",                                      soapy_iqswap);
    GetPropI0("rx_gain_calibration",                         rx_gain_calibration);
    GetPropF0("drive_digi_max",                              drive_digi_max);
    GetPropI0("split",                                       split);
    GetPropI0("duplex",                                      duplex);
    GetPropI0("sat_mode",                                    sat_mode);
    GetPropI0("radio.display_warnings",                      display_warnings);
    GetPropI0("radio.display_pacurr",                        display_pacurr);
    GetPropI0("radio.ptt_delay",                             ptt_delay);
    for (int i = 0; i < 11; i++) {
      GetPropF1("pa_trim[%d]", i,                            pa_trim[i]);
    }
    for (int i = 0; i < n_adc; i++) {
      GetPropI1("radio.adc[%d].antenna", i,                  adc[i].antenna);
      GetPropI1("radio.adc[%d].attenuation", i,              adc[i].attenuation);
      GetPropF1("radio.adc[%d].gain", i,                     adc[i].gain);
      GetPropF1("radio.adc[%d].min_gain", i,                 adc[i].min_gain);
      GetPropF1("radio.adc[%d].max_gain", i,                 adc[i].max_gain);
      GetPropI1("radio.adc[%d].agc", i,                      adc[i].agc);
      GetPropI1("radio.adc[%d].dither", i,                   adc[i].dither);
      GetPropI1("radio.adc[%d].random", i,                   adc[i].random);
      GetPropI1("radio.adc[%d].preamp", i,                   adc[i].preamp);
      GetPropI1("radio.adc[%d].alex_attenuation", i,         adc[i].alex_attenuation);
      GetPropI1("radio.adc[%d].alex_antenna", i,             adc[i].antenna);
      GetPropI1("radio.adc[%d].filter_bypass", i,            adc[i].filter_bypass);
    }
    GetPropI1("radio.adc[%d].alex_antenna", 2,               adc[2].antenna);  // for PS RX feedback
    filter_restore_state();
    band_restore_state();
    mem_restore_state();
    vfo_restore_state();
    diversity_auto_restore_state();
  }
  //
  // RX/TX profiles are needed on the client side as well,
  // since we store mode-dependent audio settings there
  //
  profiles_restore_state();
  //
  // GPIO, rigctl and MIDI should be
  // read from the local file on the client side
  //
  toolbar_restore_state();
  sliders_restore_state();
#ifdef GPIO
  gpio_restore_actions();
#endif
  rigctl_restore_state();
#ifdef MIDI
  midi_restore_state();
#endif
  dxcluster_restore_state();
  t_print("%s: radio state (except receiver/transmitter) restored.\n", __func__);
  //
  // Some post-restore operations and sanity checks.
  // -----------------------------------------------
  //
  // Re-position top window to the position in the props file, provided
  // there are at least 100 pixels left. This assumes the default setting
  // (GDK_GRAVITY_NORTH_WEST) where the "position" refers to the top left corner
  // of the window.
  //
  if ((window_x_pos < display_width[0] - 100) && (window_y_pos < display_height[0] - 100)) {
    gtk_window_move(GTK_WINDOW(top_window), window_x_pos, window_y_pos);
  }
  //
  if (!radio_is_remote) {
    //
    // Assert that the custom size does not exceed the screen size
    //
    if ((display_width[1] > display_width[0]) || (display_height[1] > display_height[0])) {
      display_width[1] = 640;
      display_height[1] = 400;
    }
    //
    // Assert that a standard size from the props file does not exceed the screen size
    //
    if ((display_width[display_size]  > display_width[0]) || (display_height[display_size] > display_height[0])) {
      display_size = 1;
    }
  }
  //
  // Re-position top window to the position in the props file, provided
  // there are at least 100 pixels left. This assumes the default setting
  // (GDK_GRAVITY_NORTH_WEST) where the "position" refers to the top left corner
  // of the window.
  //
  if ((window_x_pos < display_width[0] - 100) && (window_y_pos < display_height[0] - 100)) {
    gtk_window_move(GTK_WINDOW(top_window), window_x_pos, window_y_pos);
  }
  //
  // If the radio does not have 2 ADCs, there is no DIVERSITY
  //
  if (RECEIVERS < 2 || n_adc < 2) {
    diversity_enabled = 0;
  }
  //
  // If the N2ADR filter board is selected, this determines  most  OC settings
  //
  if (filter_board == N2ADR && !radio_is_remote) {
    radio_n2adr_oc_settings(); // Apply default OC settings for N2ADR board
  }
  //
  // If radio is not HPSDR, CW cannot be handled in radio
  //
  if (protocol == SOAPYSDR_PROTOCOL || radio_is_remote) {
    cw_keyer_internal = 0;
  }
  // Activate font/theme
  theme_set();
  load_font(which_css_font);
  g_mutex_unlock(&property_mutex);
}

void radio_save_state(void) {
  g_mutex_lock(&property_mutex);
  clearProperties();
  //
  // Save the receiver and transmitter data structures. These
  // are restored in create_receiver/create_transmitter
  //
  for (int i = 0; i < RECEIVERS; i++) {
    rx_save_state(receiver[i]);
  }
  if ((protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL) && !radio_is_remote) {
    // The only variables of interest in this receiver are
    // the antenna an the adc
    rx_save_state(receiver[PS_RX_FEEDBACK]);
  }
  if (transmitter != NULL) {
    tx_save_state(transmitter);
  }
  //
  // Obtain window position and save in props file
  //
  gtk_window_get_position(GTK_WINDOW(top_window), &window_x_pos, &window_y_pos);
  SetPropI0("WindowPositionX",                               window_x_pos);
  SetPropI0("WindowPositionY",                               window_y_pos);
  SetPropI0("slider_rows",                                   hide_status ? old_slid : slider_rows);
  SetPropI0("toolbar_rows",                                  hide_status ? old_tool : toolbar_rows);
  SetPropI0("display_height",                                display_height[1]);
  SetPropI0("rx_stack_horizontal",                           rx_stack_horizontal);
  SetPropI0("display_size",                                  display_size);
  SetPropI0("display_width",                                 display_width[1]);
  SetPropI0("optimize_touchscreen",                          optimize_for_touchscreen);
  SetPropI0("smeter3dB",                                     smeter3dB);
  SetPropI0("active_theme_index",                            active_theme_index);
  SetPropI0("gtk_dark_theme",                                gtk_dark_theme);
  SetPropI0("which_css_font",                                which_css_font);
  SetPropI0("vfo_encoder_divisor",                           vfo_encoder_divisor);
  SetPropI0("vfo_snap",                                      vfo_snap);
  SetPropI0("pan_vertical_drag_enable",                      pan_vertical_drag_enable);
  SetPropI0("mute_rx_while_transmitting",                    mute_rx_while_transmitting);
  SetPropI0("meter_type",                                    meter_type);
  SetPropI0("extended_meter",                                extended_meter);
  SetPropI0("vox_enabled",                                   vox_enabled);
  SetPropF0("vox_threshold",                                 vox_threshold);
  SetPropF0("vox_hang",                                      vox_hang);
  SetPropI0("radio.hpsdr_server",                            hpsdr_server);
  SetPropI0("radio.server_stops_protocol",                   server_stops_protocol);
  SetPropS0("radio.hpsdr_pwd",                               hpsdr_pwd);
  SetPropI0("radio.hpsdr_server.listen_port",                listen_port);
  SetPropI0("radio.server_duckdns",                          server_duckdns);
  SetPropI0("radio.server_port_fwd",                         server_port_fwd);
  SetPropS0("radio.duckdns_host",                            duckdns_host);
  SetPropS0("radio.duckdns_token",                           duckdns_token);
#ifdef TCI
  SetPropI0("tci_enable",                                    tci_enable);
  SetPropI0("tci_port",                                      tci_port);
#endif
  SetPropI0("cw_keys_reversed",                              cw_keys_reversed);
  SetPropI0("cw_keyer_speed",                                cw_keyer_speed);
  SetPropI0("cw_keyer_mode",                                 cw_keyer_mode);
  SetPropI0("cw_keyer_weight",                               cw_keyer_weight);
  SetPropI0("cw_keyer_spacing",                              cw_keyer_spacing);
  SetPropI0("cw_keyer_internal",                             cw_keyer_internal);
  SetPropI0("cw_keyer_sidetone_volume",                      cw_keyer_sidetone_volume);
  SetPropI0("cw_keyer_ptt_delay",                            cw_keyer_ptt_delay);
  SetPropI0("cw_keyer_hang_time",                            cw_keyer_hang_time);
  SetPropI0("cw_breakin",                                    cw_breakin);
  //
  // Client/Server: these are handled on the client or not handled at all.
  // For some controllers with audio codecs, some of these variable may
  // affect the behaviour of the controller
  //
  SetPropI0("mic_ptt_enabled",                               orion_mic_ptt_enabled);
  SetPropI0("mic_bias_enabled",                              orion_mic_bias_enabled);
  SetPropI0("mic_ptt_tip_bias_ring",                         orion_mic_ptt_tip);
  SetPropI0("mic_input_xlr",                                 g2_mic_input_xlr);
  SetPropI0("mic_boost",                                     mic_boost);
  SetPropI0("mic_linein",                                    mic_linein);
  SetPropF0("linein_gain",                                   linein_gain);
  SetPropI0("mute_spkr_amp",                                 mute_spkr_amp);
  SetPropI0("mute_spkr_xmit",                                mute_spkr_xmit);
  SetPropI0("open_mox_button",                               open_mox_button);
  if (!radio_is_remote) {
    SetPropI0("enable_auto_tune",                            enable_auto_tune);
    SetPropI0("enable_tx_inhibit",                           enable_tx_inhibit);
    SetPropI0("radio_sample_rate",                           soapy_radio_sample_rate);
    SetPropI0("diversity_enabled",                           diversity_enabled);
    SetPropI0("diversity_auto_mode",                         div_auto_mode);
    SetPropF0("diversity_gain",                              man_div_gain);
    SetPropF0("diversity_phase",                             man_div_phase);
    SetPropF0("diversity_cos",                               man_div_cos);
    SetPropF0("diversity_sin",                               man_div_sin);
    SetPropI0("new_pa_board",                                new_pa_board);
    SetPropI0("region",                                      region);
    SetPropI0("atlas_penelope",                              atlas_penelope);
    SetPropI0("atlas_clock_source_10mhz",                    atlas_clock_source_10mhz);
    SetPropI0("atlas_clock_source_128mhz",                   atlas_clock_source_128mhz);
    SetPropI0("atlas_mic_source",                            atlas_mic_source);
    SetPropI0("atlas_janus",                                 atlas_janus);
    SetPropI0("hl2_audio_codec",                             hl2_audio_codec);
    SetPropI0("hl2_cl1_input",                               hl2_cl1_input);
    SetPropI0("hl2_ah4_atu",                                 hl2_ah4_atu);
    SetPropI0("anan10E",                                     anan10E);
    SetPropI0("tx_out_of_band",                              tx_out_of_band_allowed);
    SetPropI0("filter_board",                                filter_board);
    SetPropI0("pa_enabled",                                  pa_enabled);
    SetPropI0("pa_power",                                    pa_power);
    SetPropI0("cw_keyer_sidetone_frequency",                 cw_keyer_sidetone_frequency);
    SetPropI0("OCtune",                                      OCtune);
    SetPropI0("OCfull_tune_time",                            OCfull_tune_time);
    SetPropI0("OCmemory_tune_time",                          OCmemory_tune_time);
    SetPropI0("calibration",                                 frequency_calibration);
    SetPropI0("receivers",                                   receivers);
    SetPropI0("iqswap",                                      soapy_iqswap);
    SetPropI0("rx_gain_calibration",                         rx_gain_calibration);
    SetPropF0("drive_digi_max",                              drive_digi_max);
    SetPropI0("split",                                       split);
    SetPropI0("duplex",                                      duplex);
    SetPropI0("sat_mode",                                    sat_mode);
    SetPropI0("radio.display_warnings",                      display_warnings);
    SetPropI0("radio.display_pacurr",                        display_pacurr);
    SetPropI0("radio.ptt_delay",                             ptt_delay);
    for (int i = 0; i < 11; i++) {
      SetPropF1("pa_trim[%d]", i,                            pa_trim[i]);
    }
    for (int i = 0; i < n_adc; i++) {
      SetPropI1("radio.adc[%d].antenna", i,                  adc[i].antenna);
      SetPropI1("radio.adc[%d].attenuation", i,              adc[i].attenuation);
      SetPropF1("radio.adc[%d].gain", i,                     adc[i].gain);
      SetPropF1("radio.adc[%d].min_gain", i,                 adc[i].min_gain);
      SetPropF1("radio.adc[%d].max_gain", i,                 adc[i].max_gain);
      SetPropI1("radio.adc[%d].agc", i,                      adc[i].agc);
      SetPropI1("radio.adc[%d].dither", i,                   adc[i].dither);
      SetPropI1("radio.adc[%d].random", i,                   adc[i].random);
      SetPropI1("radio.adc[%d].preamp", i,                   adc[i].preamp);
      SetPropI1("radio.adc[%d].alex_attenuation", i,         adc[i].alex_attenuation);
      SetPropI1("radio.adc[%d].alex_antenna", i,             adc[i].antenna);
      SetPropI1("radio.adc[%d].filter_bypass", i,            adc[i].filter_bypass);
    }
    SetPropI1("radio.adc[%d].alex_antenna", 2,               adc[2].antenna);  // for PS RX feedback
    filter_save_state();
    band_save_state();
    mem_save_state();
    vfo_save_state();
    diversity_auto_save_state();
  }
  //
  // Toolbar, Sliders, Mode settings (RX/TX local audio settings),
  // GPIO, TCI/CAT, MIDI
  // are handled on the client side in client/server operation
  //
  profiles_save_state();
  toolbar_save_state();
  sliders_save_state();
#ifdef GPIO
  gpio_save_actions();
#endif
  rigctl_save_state();
#ifdef MIDI
  midi_save_state();
#endif
  dxcluster_save_state();
  saveProperties(property_path);
  g_mutex_unlock(&property_mutex);
}

// cppcheck-suppress constParameterPointer
int radio_client_start(gpointer data) {
  const char *server = (const char *)data;
  snprintf(property_path, sizeof(property_path), "%s@%s.props", radio->name, server);
  for (unsigned int i = 0; i < strlen(property_path); i++) {
    if (property_path[i] == '/') { property_path[i] = '.'; }
    if (property_path[i] == ' ') { property_path[i] = '-'; }
  }
  gdk_window_set_cursor(gtk_widget_get_window(top_window), gdk_cursor_new(GDK_WATCH));
  rigctl_start_cw_thread(); // do this early and once
  radio_is_remote = TRUE;
  optimize_for_touchscreen = 1;
  cw_keyer_internal = 0;
  //
  // Read "local" data from the props file.
  //
  radio_restore_state();
  send_screen(cl_sock_tcp, rx_stack_horizontal, display_width[display_size]);
  radio_create_visual();
  radio_reconfigure_screen();
#ifdef GPIO
  gpio_set_orion_options();
#endif
#ifdef TCI
  if (tci_enable) {
    if (launch_tci() != 0) {
      tci_enable = 0;
    }
  }
#endif
  if (rigctl_tcp_enable) {
    launch_tcp_rigctl();
  }
#ifdef GPIO
  //
  // Post-pone GPIO initialization until here.
  // We must first set the RadioBerry/XDMA flags from
  // which gpio_init() deduces which GPIO lines NOT to use.
  gpio_init();
#endif
  for (int id = 0; id < MAX_SERIAL; id++) {
    //
    // If serial port is enabled but no success, clear "enable" flag
    //
    if (SerialPorts[id].enable) {
      SerialPorts[id].enable = launch_serial_rigctl(id);
    }
  }
  if (SerialPorts[MAX_SERIAL].enable) {
    SerialPorts[MAX_SERIAL].enable = launch_serial_ptt(MAX_SERIAL);
  }
  if (transmitter != NULL) {
    tx_restore_state(transmitter);
    if (transmitter->local_audio) {
      if (audio_open_input(transmitter) != 0) {
        t_print("%s: audio_open_input failed\n", __func__);
        transmitter->local_audio = 0;
      }
    }
  }
  for (int i = 0; i < receivers; i++) {
    rx_restore_state(receiver[i]);  // this ONLY restores local display settings
    if (receiver[i]->local_audio) {
      if (audio_open_output(receiver[i]) < 0) {
        receiver[i]->local_audio = 0;
      }
    }
  }
  radio_reconfigure();
  g_idle_add(ext_vfo_update, NULL);
  gdk_window_set_cursor(gtk_widget_get_window(top_window), gdk_cursor_new(GDK_ARROW));
#ifdef MIDI
  for (int i = 0; i < n_midi_devices; i++) {
    if (midi_devices[i].active) {
      //
      // Normally the "active" flags marks a MIDI device that is up and running.
      // It is hi-jacked by the props file to indicate the device should be
      // opened, so we set it to zero. Upon successfull opening of the MIDI device,
      // it will be set again.
      //
      midi_devices[i].active = 0;
      register_midi_device(i);
    }
  }
#endif
  dxcluster_init();
  for (int i = 0; i < receivers; i++) {
    send_startstop_rxspectrum(cl_sock_tcp, i, 1);
  }
  if (open_test_menu) {
    test_menu(top_window);
  }
  mox_button(open_mox_button);
  start_vfo_timer();
  remote_started = TRUE;
  //
  // Now the radio is up and running. Connect "Radio" keyboard interceptor
  //
  g_signal_handler_disconnect(top_window, keypress_signal_id);
  keypress_signal_id = g_signal_connect(top_window, "key_press_event", G_CALLBACK(radio_keypress_cb), NULL);
  //
  // Start client threads. They live forever.
  //
  g_thread_new("client_udp", client_udp_thread, NULL);
  g_thread_new("client_cw", client_sidetone_thread, transmitter);
  g_idle_add(ext_vfo_update, NULL);
  return 0;
}

///////////////////////////////////////////////////////////////////////////////////////////
//
// A mechanism to make ComboBoxes "touchscreen-friendly".
// If the variable "optimize_for_touchscreen" is nonzero, their
// behaviour is modified such that they only react on "button release"
// events, the first release event pops up the menu, the second one makes
// the choice.
//
// This is necessary since a "slow click" (with some delay between press and release)
// leads you nowhere: the PRESS event lets the menu open, it grabs the focus, and
// the RELEASE event makes the choice. With a mouse this is no problem since you
// hold the button while making a choice, but with a touch-screen it may make the
// GUI un-usable.
//
// The variable "optimize_for_touchscreen" can be changed in the RADIO menu (or whereever
// it is decided to move this).
//
///////////////////////////////////////////////////////////////////////////////////////////

// cppcheck-suppress constParameterCallback
static gboolean eventbox_callback(GtkWidget *widget, GdkEvent *event, gpointer data) {
  //
  // data is the ComboBox that is contained in the EventBox
  //
  if (event->type == GDK_BUTTON_RELEASE) {
    gtk_combo_box_popup(GTK_COMBO_BOX(data));
  }
  return TRUE;
}

/////////////////////////////////////////////////////////////////////////////////////////////////////////
//
// GTK exensions:
// my_combo_attach()
// my_scroll_cb()
// my_range_value_as_int()
//
/////////////////////////////////////////////////////////////////////////////////////////////////////////

//
// This function has to be called instead of "gtk_grid_attach" for ComboBoxes.
// Basically, it creates an EventBox and puts the ComboBox therein,
// such that all events (mouse clicks) go to the EventBox. This ignores
// everything except "button release" events, in this case it lets the ComboBox
// pop-up the menu which then goes to the foreground.
// Then, the choice can be made from the menu in the usual way.
//
void my_combo_attach(GtkGrid *grid, GtkWidget *combo, int row, int col, int spanrow, int spancol) {
  if (optimize_for_touchscreen) {
    GtkWidget *eventbox = gtk_event_box_new();
    g_signal_connect( eventbox, "event",   G_CALLBACK(eventbox_callback),   combo);
    gtk_container_add(GTK_CONTAINER(eventbox), combo);
    gtk_event_box_set_above_child(GTK_EVENT_BOX(eventbox), TRUE);
    gtk_grid_attach(GTK_GRID(grid), eventbox, row, col, spanrow, spancol);
  } else {
    gtk_grid_attach(GTK_GRID(grid), combo, row, col, spanrow, spancol);
  }
}

//
// On MacOS (at least), a mouse scroll wheel may generate "ticks" with
// a large delta via issuing GDK_SCROLL_SMOOTH events.
// This function can be connected to a "scroll-event" signal and
// replaces the "normal" handler, such that "smooth" scroll events
// use one step increment per tick. The "set_value" calls then trigger
// the "value-changed" signal for the widget.
//
gboolean my_scroll_cb(GtkWidget *w, GdkEventScroll *ev, gpointer data) {
  GtkAdjustment *adj = gtk_range_get_adjustment(GTK_RANGE(w));
  double step = gtk_adjustment_get_step_increment(adj);
  double value = gtk_adjustment_get_value(adj);

  if (ev->direction == GDK_SCROLL_UP || ev->direction == GDK_SCROLL_DOWN) {
    gtk_adjustment_set_value(adj, value + step);
    return TRUE; // signal handling finished.
  } else if (ev->direction == GDK_SCROLL_DOWN || ev->direction == GDK_SCROLL_LEFT) {
    gtk_adjustment_set_value(adj, value - step);
    return TRUE; // signal handling finished
  } else if (ev->direction == GDK_SCROLL_SMOOTH) {
    double dx, dy;
    gdk_event_get_scroll_deltas((GdkEvent *)ev, &dx, &dy);
    //
    // The scroll wheel of My mouse only generates non-zero dy values,
    // but this may be different on other devices. There may even be two-dimensional
    // devices that generate both X and Y displacements.
    // I shall take the direction with larger absolute value and then
    // decide upon the sign.
    //
    double sign;
    if (fabs(dy) >= fabs(dx)) {
      sign = (dy >= 0) ? 1.0 : -1.0;
    } else {
      sign = (dx >= 0) ? 1.0 : -1.0;
    }
    gtk_adjustment_set_value(adj, value + sign * step);
    return TRUE; // signal handling finished
  }

  return FALSE; // fall back to default handler
}

//
// For spin buttons, the GTK API has a method "obtain value as int"
// that can be used to round the widget's value to the nearest integer.
// A similar function gtk_range_get_value_as_int() that could be applied
// to a GtkRange is however missing. Therefore we implement such a beast
// here
//
int my_range_get_value_as_int(GtkRange *r) {
  double val = gtk_range_get_value(r);
  int ret;
  if (val >= 0) {
    ret = (int)(val + 0.5);
  } else {
    ret = -(int)(-val + 0.5);
  }
  return ret;
}

//
// This is used in several places (ant_menu, oc_menu, pa_menu)
// and determines the highest band that the radio can use
// (xvtr bands are not counted here)
//

int radio_max_band(void) {
  int max = BANDS - 1;
  switch (device) {
  case DEVICE_HERMES_LITE:
  case DEVICE_HERMES_LITE2:
  case NEW_DEVICE_HERMES_LITE:
  case NEW_DEVICE_HERMES_LITE2:
    max = band10;
    break;
  case SOAPYSDR_USB_DEVICE:
    // This function will not be called for SOAPY
    max = BANDS - 1;
    break;
  default:
    // nearly all HPSDR radios extend to the 6m band
    max = band6;
    break;
  }
  return max;
}

int radio_server_protocol_stop(gpointer data) {
  //
  // stop protocol via GTK queue
  //
  radio_protocol_stop();
  return G_SOURCE_REMOVE;
}

void radio_protocol_stop(void) {
  if (!radio_protocol_running) { return; }
  radio_set_mox(0);
  usleep(100000);
  switch (protocol) {
  case ORIGINAL_PROTOCOL:
    old_protocol_stop();
    break;
  case NEW_PROTOCOL:
    new_protocol_menu_stop();
    break;
  case SOAPYSDR_PROTOCOL:
#ifdef SOAPYSDR
    //
    // The transmitter is not stopped. If the Soapy receiver(s) are
    // stopped, there will we no further calls to tx_add_mic_sample()
    // and thus no calls to soapy_protocol_iq_samples() and
    // SoapySDRDevice_writeStream() but the TX continues.
    //
    // This seems to be important for LIME where stopping/restarting
    // the transmitter induces a rather long spin-up phase until
    // the clocks have been stabilized.
    //
    soapy_protocol_stop_receivers();
#endif
    break;
  }
  radio_protocol_running = 0;
}

int radio_server_protocol_run(gpointer data) {
  //
  // start protocol via GTK queue
  //
  radio_protocol_run();
  return G_SOURCE_REMOVE;
}

void radio_protocol_run(void) {
  if (radio_protocol_running) { return; }
  switch (protocol) {
  case ORIGINAL_PROTOCOL:
    old_protocol_run();
    break;
  case NEW_PROTOCOL:
    new_protocol_menu_start();
    break;
  case SOAPYSDR_PROTOCOL:
#ifdef SOAPYSDR
    switch (RECEIVERS) {
    case 1:
      soapy_protocol_start_single_receiver(receiver[0]);
      break;
    case 2:
      soapy_protocol_start_dual_receiver(receiver[0], receiver[1]);
      break;
    default:
      t_print("%s:WARNING:SOAPY:only 1 or 2 receivers allowed\n", __func__);
    }
#endif
    break;
  }
  radio_protocol_running = 1;
}

void radio_protocol_restart(void) {
  radio_protocol_stop();
  usleep(200000);
  radio_protocol_run();
}

static gpointer auto_tune_thread(gpointer data) {
  //
  // This routine is triggered when an "auto tune" event
  // occurs, which usually is triggered by an input.
  //
  // Start TUNEing and keep TUNEing until the auto_tune_flag
  // becomes zero. Abort TUNEing if it takes too long
  //
  // To avoid race conditions, there are two flags:
  // auto_tune_flag is set while this thread is running
  // auto_tune_end  signals that tune can stop
  //
  // The thread will not terminate until auto_tune_end is flagged,
  // but  it may stop tuning before.
  //
  int count = 0;
  g_idle_add(ext_radio_set_tune, GINT_TO_POINTER(1));
  for (;;) {
    if (count >= 0) {
      count++;
    }
    usleep(50000);
    if (auto_tune_end) {
      g_idle_add(ext_radio_set_tune, GINT_TO_POINTER(0));
      break;
    }
    if (count >= 200) {
      g_idle_add(ext_radio_set_tune, GINT_TO_POINTER(0));
      count = -1;
    }
  }
  usleep(50000);       // debouncing
  auto_tune_flag = 0;
  return NULL;
}

void radio_start_auto_tune(void) {
  static GThread *tune_thread_id = NULL;
  if (tune_thread_id) {
    auto_tune_end  = 1;
    g_thread_join(tune_thread_id);
  }
  auto_tune_flag = 1;
  auto_tune_end  = 0;
  tune_thread_id = g_thread_new("TUNE", auto_tune_thread, NULL);
}

//
// The next four functions implement a temporary change
// of settings during capture/replay.
//
void radio_start_capture(void) {
  //
  // - turn off  equalisers for both RX but keep the state in rx
  //
  for (int i = 0; i < receivers; i++) {
    rx_capture_start(receiver[i]);
  }
}

void radio_end_capture(void) {
  //
  // - normalise what has been captured
  // - restore  RX equaliser on/off flags
  //
  double max = 0.0;
  //
  // Note: when using AGC, this normalization should not
  //       be necessary except for the weakest signals on
  //       the quietest bands.
  //
  for (int i = 0; i < capture_record_pointer; i++) {
    double t = fabs(capture_data[i]);
    if (t > max) { max = t; }
  }
  if (max > 0.05) {
    //
    // If max. amplitude is below -25 dB, then assume this
    // is "noise only" and do not normalise
    //
    max = 1.0 / max;  // scale factor
    for (int i = 0; i < capture_record_pointer; i++) {
      capture_data[i] *= max;
    }
  }
  //
  // restore equalizer state
  //
  for (int i = 0; i < receivers; i++) {
    rx_capture_end(receiver[i]);
  }
}

void radio_start_xmit_captured_data(void) {
  if (transmitter != NULL) {
    tx_xmit_captured_data_start(transmitter);
  }
}

void radio_end_xmit_captured_data(void) {
  if (transmitter != NULL) {
    tx_xmit_captured_data_end(transmitter);
  }
}

//
// utility function needed e.g. for qsort
//
int compare_doubles(const void *a, const void *b) {
  double arg1 = *(const double *)a;
  double arg2 = *(const double *)b;
  if (arg1 < arg2) { return -1; }
  if (arg1 > arg2) { return 1; }
  return 0;
}

