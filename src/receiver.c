/* Copyright (C)
*  2017 - John Melton, G0ORX/N6LYT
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

#include <wdsp.h>

#include "agc.h"
#include "audio.h"
#include "band.h"
#include "bandstack.h"
#include "channel.h"
#include "client_server.h"
#include "diversity_auto.h"
#include "discovered.h"
#include "ext.h"
#include "filter.h"
#include "main.h"
#include "meter.h"
#include "message.h"
#include "mode.h"
#include "new_menu.h"
#include "new_protocol.h"
#include "old_protocol.h"
#include "profiles.h"
#include "property.h"
#include "radio.h"
#include "receiver.h"
#include "rx_panadapter.h"
#include "sliders.h"
#ifdef SOAPYSDR
  #include "soapy_protocol.h"
#endif
#ifdef TCI
  #include "tci.h"
  #include "tci_audio.h"
#endif
#include "transmitter.h"
#include "vfo.h"
#include "waterfall.h"

#define min(x,y) (x<y?x:y)
#define max(x,y) (x<y?y:x)

static int last_x, last_y;
static gboolean has_movedx = FALSE;
static gboolean has_movedy = FALSE;
static gboolean pressed = FALSE;
static gboolean making_active = FALSE;

//
// PART 1. Functions releated to the receiver display
//

// cppcheck-suppress constParameterCallback
static void rx_weak_notify(gpointer data, GObject  *obj) {
  const RECEIVER *rx = (RECEIVER *)data;
  t_print("%s: id=%d obj=%p\n", __func__, rx->id, obj);
}

// cppcheck-suppress constParameterPointer
gboolean rx_button_press_event(GtkWidget *widget, GdkEventButton *event, gpointer data, int from) {
  const RECEIVER *rx = (RECEIVER *)data;
  if (rx == active_receiver || diversity_enabled) {
    if (event->button == GDK_BUTTON_PRIMARY) {
      last_x = (int)(event->x + 0.5);
      last_y = (int)(event->y + 0.5);
      has_movedx = has_movedy = FALSE;
      pressed = TRUE;
    } else if (event->button == GDK_BUTTON_SECONDARY) {
      g_idle_add(ext_start_rx_menu, NULL);
    }
  } else {
    making_active = TRUE;
  }
  return TRUE;
}

void rx_set_active(RECEIVER *rx) {
  if (radio_is_remote) {
    send_rx_select(cl_sock_tcp, rx->id);
  }
  //
  // Abort any frequency entering in the current receiver
  //
  vfo_num_pad(-1, active_receiver->id);
  //
  // Make rx the new active receiver
  //
  active_receiver = rx;
  g_idle_add(menu_active_receiver_changed, NULL);
  g_idle_add(ext_vfo_update, NULL);
  g_idle_add(sliders_active_receiver_changed, NULL);
  //
  // Changing the active receiver flips the TX vfo
  // and possibly the TX band
  //
  if (!radio_is_remote) {
    radio_tx_vfo_changed();
    radio_apply_band_settings(0, 0);
  }
}

// cppcheck-suppress constParameterPointer
gboolean rx_button_release_event(GtkWidget *widget, GdkEventButton *event, gpointer data, int from) {
  RECEIVER *rx = (RECEIVER *)data;
  const RECEIVER *rx0 = rx;
  int id = rx->id;
  int id0 = id;
  //
  // When running DIVERSITY, horiozontal motion affects RX1 frequency
  //
  if (diversity_enabled) {
    rx0 = receiver[0];
    id0 = rx0->id;
  }
  if (making_active) {
    making_active = FALSE;
    rx_set_active(rx);
    if (event->button == GDK_BUTTON_SECONDARY) {
      g_idle_add(ext_start_rx_menu, NULL);
    }
  } else {
    if (pressed) {
      int x = (int)(event->x + 0.5);
      int y = (int)(event->y + 0.5);
      int dy = (y - last_y) / 5;
      if (event->button == GDK_BUTTON_PRIMARY) {
        if (has_movedx) {
          // drag
          vfo_id_move(id0, (long long)((x - last_x)*rx0->cB), vfo_snap);
          last_x = x;
        } else {
          //
          // Calculate target frequency and move to that one
          // Add 0.5 to pixel number, so on a 800 pix screen the pix numbers
          // 0...799 are converted to 0.5, 1.5, ... 799.5
          //
          long long f = (long long) (rx->cA + rx->cB * ((double) x + 0.5));
          //
          // Add center frequency
          //
          f += vfo[id0].frequency;
          vfo_id_move_to(id0, f, vfo_snap);
        }
        if (has_movedy && from == 0 && pan_vertical_drag_enable) {
          rx->panadapter_low += dy;
          //
          // Keep value within reasonable bounds
          //
          rx->panadapter_low = 5 * (rx->panadapter_low / 5);
          if (rx->panadapter_low < -160) { rx->panadapter_low = -160; }
          if (rx->panadapter_low > rx->panadapter_high - 50) { rx->panadapter_low = rx->panadapter_high - 50; }
          last_y = y;
        }
        pressed = FALSE;
      }
    }
  }
  return TRUE;
}

gboolean rx_motion_notify_event(GtkWidget *widget, GdkEventMotion *event, gpointer data, int from) {
  int x, y;
  GdkModifierType state;
  RECEIVER *rx = (RECEIVER *)data;
  const RECEIVER *rx0 = rx;
  int id = rx->id;
  int id0 = id;
  //
  // When running DIVERSITY, horiozontal motion affects RX1 frequency
  //
  if (diversity_enabled) {
    rx0 = receiver[0];
    id0 = rx0->id;
  }
  //
  // This solves a problem observed since with GTK about mid-2023:
  // when re-focusing a (sub-)menu window after it has lost focus,
  // it may happen that the button press event for "re-focusing"
  // the menu window also ends up in the receiver panel, and that
  // the subsequent button release event is not forwarded to the
  // receiver panal.
  // Subsequent mouse moves (without a button pressed) then led to
  // wild VFO frequency changes. The first temporary solution was to
  // ignore all button press events if a (sub-)menu window is open, but
  // this reduces piHPSDR functionality. Now we solve this problem by
  // looking HERE if the mouse button is pressed, and if not, ignore the
  // move.
  //
  int button_down = (event->state & (GDK_BUTTON1_MASK | GDK_BUTTON2_MASK)) != 0;
  //
  // if !pressed, we may come from the destruction
  // of a menu, and should not move the VFO.
  //
  if (!making_active && pressed && button_down) {
    gdk_window_get_device_position (event->window,
                                    event->device,
                                    &x,
                                    &y,
                                    &state);
    //
    // Sometimes it turned out to be difficult to "jump" to a
    // new frequency by just clicking in the panadaper. Futher analysis
    // showed that there were "moves" with zero offset arriving between
    // pressing and releasing the mouse button.
    // Accepting such a "move" between a  "press" and the next "release" event
    // sets "has_moved" and results in a "VFO drag" instead of a "VFO set".
    //
    // So we do the following:
    // - "moves" with zero offset are always ignored
    // - the first "move" to be accepted after a "press" must lead us
    //   at least 2 pixels away from the original position.
    //
    int dx = x - last_x;
    int dy = (y - last_y) / 5;
    if (dx != 0) {
      if (has_movedx || dx < -1 || dx > 1) {
        vfo_id_move(id0, (long long)((double)dx * rx0->cB), FALSE);
        last_x = x;
        has_movedx = TRUE;
      }
    }
    if (dy != 0 && from == 0 && pan_vertical_drag_enable) {
      if (has_movedy || dy < -1 || dy > 1) {
        rx->panadapter_low += dy;
        last_y = y;
        has_movedy = TRUE;
        //
        // Keep value within reasonable bounds
        //
        if (rx->panadapter_low < -160) { rx->panadapter_low = -160; }
        if (rx->panadapter_low > rx->panadapter_high - 50) { rx->panadapter_low = rx->panadapter_high - 50; }
      }
    }
  }
  return TRUE;
}

// cppcheck-suppress constParameterPointer
gboolean rx_scroll_event(GtkWidget *widget, const GdkEventScroll *event, gpointer data, int from) {
  int step = (event->state & GDK_SHIFT_MASK) ? 10 : 1;
  int id = active_receiver->id;
  if (diversity_enabled) { id = 0; }
  //
  // On one of my Macs, the shift key modifies scroll up/down to scroll left/right,
  // therefore treat BOTH down and right as "right"
  //
  if (event->direction == GDK_SCROLL_DOWN || event->direction == GDK_SCROLL_RIGHT) { step = -step; }
  vfo_id_step(id, step);
  return TRUE;
}

void rx_save_state(const RECEIVER *rx) {
  //
  // For a PS_RX_FEEDBACK, we only store/restore the ADC
  // This is currently hard-wired to ADC0, but can be changed
  // by manually editing the props file.
  //
  SetPropI1("receiver.%d.adc", rx->id,                        rx->adc);
  if (rx->id == PS_RX_FEEDBACK) { return; }
  //
  // Now save everything that  is local to the client
  //
  SetPropI1("receiver.%d.audio_channel", rx->id,                rx->audio_channel);
  SetPropI1("receiver.%d.local_audio", rx->id,                  rx->local_audio);
  SetPropS1("receiver.%d.audio_name", rx->id,                   rx->audio_name);
  SetPropI1("receiver.%d.mute_when_not_active", rx->id,         rx->mute_when_not_active);
  SetPropI1("receiver.%d.mute_radio", rx->id,                   rx->mute_radio);
  SetPropI1("receiver.%d.panadapter_low", rx->id,               rx->panadapter_low);
  SetPropI1("receiver.%d.pan_low_automatic", rx->id,            rx->pan_low_automatic);
  SetPropI1("receiver.%d.panadapter_high", rx->id,              rx->panadapter_high);
  SetPropI1("receiver.%d.panadapter_step", rx->id,              rx->panadapter_step);
  SetPropI1("receiver.%d.panadapter_peaks_on", rx->id,          rx->panadapter_peaks_on);
  SetPropI1("receiver.%d.panadapter_num_peaks", rx->id,         rx->panadapter_num_peaks);
  SetPropI1("receiver.%d.panadapter_ignore_range_divider", rx->id, rx->panadapter_ignore_range_divider);
  SetPropI1("receiver.%d.panadapter_hide_noise_filled", rx->id, rx->panadapter_hide_noise_filled);
  SetPropI1("receiver.%d.panadapter_peaks_in_passband_filled", rx->id, rx->panadapter_peaks_in_passband_filled);
  SetPropI1("receiver.%d.display_waterfall", rx->id,            rx->display_waterfall);
  SetPropI1("receiver.%d.display_panadapter", rx->id,           rx->display_panadapter);
  SetPropI1("receiver.%d.display_filled", rx->id,               rx->display_filled);
  SetPropI1("receiver.%d.display_gradient", rx->id,             rx->display_gradient);
  SetPropI1("receiver.%d.waterfall_low", rx->id,                rx->waterfall_low);
  SetPropI1("receiver.%d.waterfall_high", rx->id,               rx->waterfall_high);
  SetPropI1("receiver.%d.waterfall_automatic", rx->id,          rx->waterfall_automatic);
  SetPropI1("receiver.%d.waterfall_percent", rx->id,            rx->waterfall_percent);
  SetPropF1("receiver.%d.tci_volume", rx->id,                   rx->tci_volume);
  if (!radio_is_remote) {
    SetPropI1("receiver.%d.smetermode", rx->id,                 rx->smetermode);
    SetPropI1("receiver.%d.low_latency", rx->id,                rx->low_latency);
    SetPropI1("receiver.%d.fft_size", rx->id,                   rx->fft_size);
    SetPropI1("receiver.%d.sample_rate", rx->id,                rx->sample_rate);
    SetPropI1("receiver.%d.filter_low", rx->id,                 rx->filter_low);
    SetPropI1("receiver.%d.filter_high", rx->id,                rx->filter_high);
    SetPropI1("receiver.%d.fps", rx->id,                        rx->fps);
    SetPropI1("receiver.%d.display_detector_mode", rx->id,      rx->display_detector_mode);
    SetPropI1("receiver.%d.display_average_mode", rx->id,       rx->display_average_mode);
    SetPropF1("receiver.%d.display_average_time", rx->id,       rx->display_average_time);
    SetPropF1("receiver.%d.volume", rx->id,                     rx->volume);
    SetPropI1("receiver.%d.agc", rx->id,                        rx->agc);
    SetPropF1("receiver.%d.agc_gain", rx->id,                   rx->agc_gain);
    SetPropI1("receiver.%d.agc_automatic_gain", rx->id,         rx->agc_automatic_gain);
    SetPropF1("receiver.%d.agc_hang_threshold", rx->id,         rx->agc_hang_threshold);
    SetPropI1("receiver.%d.nb", rx->id,                         rx->nb);
    SetPropI1("receiver.%d.nr", rx->id,                         rx->nr);
    SetPropI1("receiver.%d.anf", rx->id,                        rx->anf);
    SetPropI1("receiver.%d.anf_taps", rx->id,                   rx->anf_taps);
    SetPropI1("receiver.%d.anf_delay", rx->id,                  rx->anf_delay);
    SetPropF1("receiver.%d.anf_gain", rx->id,                   rx->anf_gain);
    SetPropF1("receiver.%d.anf_leakage", rx->id,                rx->anf_leakage);
    SetPropI1("receiver.%d.fm_limiter", rx->id,                 rx->fm_limiter);
    SetPropF1("receiver.%d.fm_limiter_gain", rx->id,            rx->fm_limiter_gain);
    SetPropI1("receiver.%d.sam_sb_mode", rx->id,                rx->sam_sb_mode);
    SetPropI1("receiver.%d.snb", rx->id,                        rx->snb);
    SetPropI1("receiver.%d.nr_agc", rx->id,                     rx->nr_agc);
    SetPropI1("receiver.%d.nr2_gain_method", rx->id,            rx->nr2_gain_method);
    SetPropI1("receiver.%d.nr2_npe_method", rx->id,             rx->nr2_npe_method);
    SetPropF1("receiver.%d.nr2_trained_threshold", rx->id,      rx->nr2_trained_threshold);
    SetPropF1("receiver.%d.nr2_trained_t2", rx->id,             rx->nr2_trained_t2);
    SetPropI1("receiver.%d.nr2_post", rx->id,                   rx->nr2_post);
    SetPropI1("receiver.%d.nr2_post_taper", rx->id,             rx->nr2_post_taper);
    SetPropI1("receiver.%d.nbp_window", rx->id,                 rx->nbp_window);
    SetPropI1("receiver.%d.agc_custom_attack", rx->id,          rx->agc_custom_attack);
    SetPropI1("receiver.%d.agc_custom_decay", rx->id,           rx->agc_custom_decay);
    SetPropI1("receiver.%d.agc_custom_hang", rx->id,            rx->agc_custom_hang);
    SetPropI1("receiver.%d.agc_custom_slope", rx->id,           rx->agc_custom_slope);
    SetPropI1("receiver.%d.nr2_post_nlevel", rx->id,            rx->nr2_post_nlevel);
    SetPropI1("receiver.%d.nr2_post_factor", rx->id,            rx->nr2_post_factor);
    SetPropI1("receiver.%d.nr2_post_rate", rx->id,              rx->nr2_post_rate);
    SetPropI1("receiver.%d.nb2_mode", rx->id,                   rx->nb2_mode);
    SetPropF1("receiver.%d.nb_tau", rx->id,                     rx->nb_tau);
    SetPropF1("receiver.%d.nb_advtime", rx->id,                 rx->nb_advtime);
    SetPropF1("receiver.%d.nb_hang", rx->id,                    rx->nb_hang);
    SetPropF1("receiver.%d.nb_thresh", rx->id,                  rx->nb_thresh);
    SetPropI1("receiver.%d.nnr_model", rx->id,                  rx->nnr_model);
    SetPropF1("receiver.%d.nnr_floor", rx->id,                  rx->nnr_floor);
    SetPropF1("receiver.%d.nr4_reduction_amount", rx->id,       rx->nr4_reduction_amount);
    SetPropF1("receiver.%d.nr4_smoothing_factor", rx->id,       rx->nr4_smoothing_factor);
    SetPropF1("receiver.%d.nr4_whitening_factor", rx->id,       rx->nr4_whitening_factor);
    SetPropF1("receiver.%d.nr4_noise_rescale", rx->id,          rx->nr4_noise_rescale);
    SetPropF1("receiver.%d.nr4_post_threshold", rx->id,         rx->nr4_post_threshold);
    SetPropI1("receiver.%d.nr4_noise_scaling_type", rx->id,     rx->nr4_noise_scaling_type);
    SetPropI1("receiver.%d.deviation", rx->id,                  rx->deviation);
    SetPropI1("receiver.%d.squelch_enable", rx->id,             rx->squelch_enable);
    SetPropF1("receiver.%d.squelch", rx->id,                    rx->squelch);
    SetPropI1("receiver.%d.binaural", rx->id,                   rx->binaural);
    SetPropI1("receiver.%d.zoom", rx->id,                       rx->zoom);
    SetPropI1("receiver.%d.pan", rx->id,                        rx->pan);
    SetPropI1("receiver.%d.eq_enable", rx->id,                  rx->eq_enable);
    for (int i = 0; i < 3; i++) {
      SetPropI2("receiver.%d.notch[%d].enable", rx->id, i,      rx->multi_notch_enable[i]);
      SetPropF2("receiver.%d.notch[%d].center", rx->id, i,      rx->multi_notch_center[i]);
      SetPropF2("receiver.%d.notch[%d].width", rx->id, i,       rx->multi_notch_width[i]);
    }
    for (int i = 0; i < 11; i++) {
      SetPropF2("receiver.%d.eq_freq[%d]", rx->id, i,           rx->eq_freq[i]);
      SetPropF2("receiver.%d.eq_gain[%d]", rx->id, i,           rx->eq_gain[i]);
    }
  }
}

void rx_restore_state(RECEIVER *rx) {
  //
  // For a PS_RX_FEEDBACK, we only store/restore the ADC
  // This is currently hard-wired to ADC0, but can be changed
  // by manually editing the props file.
  //
  GetPropI1("receiver.%d.adc", rx->id,                        rx->adc);
  if (rx->id == PS_RX_FEEDBACK) { return; }
  //
  // First restore data that is "local" to the client
  //
  GetPropI1("receiver.%d.audio_channel", rx->id,                rx->audio_channel);
  GetPropI1("receiver.%d.local_audio", rx->id,                  rx->local_audio);
  GetPropS1("receiver.%d.audio_name", rx->id,                   rx->audio_name);
  GetPropI1("receiver.%d.mute_when_not_active", rx->id,         rx->mute_when_not_active);
  GetPropI1("receiver.%d.mute_radio", rx->id,                   rx->mute_radio);
  GetPropI1("receiver.%d.panadapter_low", rx->id,               rx->panadapter_low);
  GetPropI1("receiver.%d.pan_low_automatic", rx->id,            rx->pan_low_automatic);
  GetPropI1("receiver.%d.panadapter_high", rx->id,              rx->panadapter_high);
  GetPropI1("receiver.%d.panadapter_step", rx->id,              rx->panadapter_step);
  GetPropI1("receiver.%d.panadapter_peaks_on", rx->id,          rx->panadapter_peaks_on);
  GetPropI1("receiver.%d.panadapter_num_peaks", rx->id,         rx->panadapter_num_peaks);
  GetPropI1("receiver.%d.panadapter_ignore_range_divider", rx->id, rx->panadapter_ignore_range_divider);
  GetPropI1("receiver.%d.panadapter_hide_noise_filled", rx->id, rx->panadapter_hide_noise_filled);
  GetPropI1("receiver.%d.panadapter_peaks_in_passband_filled", rx->id, rx->panadapter_peaks_in_passband_filled);
  GetPropI1("receiver.%d.display_waterfall", rx->id,            rx->display_waterfall);
  GetPropI1("receiver.%d.display_panadapter", rx->id,           rx->display_panadapter);
  GetPropI1("receiver.%d.display_filled", rx->id,               rx->display_filled);
  GetPropI1("receiver.%d.display_gradient", rx->id,             rx->display_gradient);
  GetPropI1("receiver.%d.waterfall_low", rx->id,                rx->waterfall_low);
  GetPropI1("receiver.%d.waterfall_high", rx->id,               rx->waterfall_high);
  GetPropI1("receiver.%d.waterfall_automatic", rx->id,          rx->waterfall_automatic);
  GetPropI1("receiver.%d.waterfall_percent", rx->id,            rx->waterfall_percent);
  GetPropF1("receiver.%d.tci_volume", rx->id,                   rx->tci_volume);
  if (!radio_is_remote) {
    GetPropI1("receiver.%d.smetermode", rx->id,                 rx->smetermode);
    GetPropI1("receiver.%d.low_latency", rx->id,                rx->low_latency);
    GetPropI1("receiver.%d.fft_size", rx->id,                   rx->fft_size);
    GetPropI1("receiver.%d.sample_rate", rx->id,                rx->sample_rate);
    //
    // This may happen if the firmware was down-graded from P2 to P1
    //
    if (protocol == ORIGINAL_PROTOCOL && rx->sample_rate > 384000) {
      rx->sample_rate = 384000;
    }
    GetPropI1("receiver.%d.filter_low", rx->id,                 rx->filter_low);
    GetPropI1("receiver.%d.filter_high", rx->id,                rx->filter_high);
    GetPropI1("receiver.%d.fps", rx->id,                        rx->fps);
    GetPropI1("receiver.%d.display_detector_mode", rx->id,      rx->display_detector_mode);
    GetPropI1("receiver.%d.display_average_mode", rx->id,       rx->display_average_mode);
    GetPropF1("receiver.%d.display_average_time", rx->id,       rx->display_average_time);
    GetPropF1("receiver.%d.volume", rx->id,                     rx->volume);
    GetPropI1("receiver.%d.agc", rx->id,                        rx->agc);
    GetPropI1("receiver.%d.agc_automatic_gain", rx->id,         rx->agc_automatic_gain);
    GetPropF1("receiver.%d.agc_gain", rx->id,                   rx->agc_gain);
    GetPropF1("receiver.%d.agc_hang_threshold", rx->id,         rx->agc_hang_threshold);
    GetPropI1("receiver.%d.nb", rx->id,                         rx->nb);
    GetPropI1("receiver.%d.nr", rx->id,                         rx->nr);
    GetPropI1("receiver.%d.anf", rx->id,                        rx->anf);
    GetPropI1("receiver.%d.anf_taps", rx->id,                   rx->anf_taps);
    GetPropI1("receiver.%d.anf_delay", rx->id,                  rx->anf_delay);
    GetPropF1("receiver.%d.anf_gain", rx->id,                   rx->anf_gain);
    GetPropF1("receiver.%d.anf_leakage", rx->id,                rx->anf_leakage);
    GetPropI1("receiver.%d.fm_limiter", rx->id,                 rx->fm_limiter);
    GetPropF1("receiver.%d.fm_limiter_gain", rx->id,            rx->fm_limiter_gain);
    GetPropI1("receiver.%d.sam_sb_mode", rx->id,                rx->sam_sb_mode);
    GetPropI1("receiver.%d.snb", rx->id,                        rx->snb);
    GetPropI1("receiver.%d.nr_agc", rx->id,                     rx->nr_agc);
    GetPropI1("receiver.%d.nr2_gain_method", rx->id,            rx->nr2_gain_method);
    GetPropI1("receiver.%d.nr2_npe_method", rx->id,             rx->nr2_npe_method);
    GetPropF1("receiver.%d.nr2_trained_threshold", rx->id,      rx->nr2_trained_threshold);
    GetPropF1("receiver.%d.nr2_trained_t2", rx->id,             rx->nr2_trained_t2);
    GetPropI1("receiver.%d.nr2_post", rx->id,                   rx->nr2_post);
    GetPropI1("receiver.%d.nr2_post_taper", rx->id,             rx->nr2_post_taper);
    GetPropI1("receiver.%d.nbp_window", rx->id,                 rx->nbp_window);
    GetPropI1("receiver.%d.agc_custom_attack", rx->id,          rx->agc_custom_attack);
    GetPropI1("receiver.%d.agc_custom_decay", rx->id,           rx->agc_custom_decay);
    GetPropI1("receiver.%d.agc_custom_hang", rx->id,            rx->agc_custom_hang);
    GetPropI1("receiver.%d.agc_custom_slope", rx->id,           rx->agc_custom_slope);
    GetPropI1("receiver.%d.nr2_post_nlevel", rx->id,            rx->nr2_post_nlevel);
    GetPropI1("receiver.%d.nr2_post_factor", rx->id,            rx->nr2_post_factor);
    GetPropI1("receiver.%d.nr2_post_rate", rx->id,              rx->nr2_post_rate);
    GetPropI1("receiver.%d.nb2_mode", rx->id,                   rx->nb2_mode);
    GetPropF1("receiver.%d.nb_tau", rx->id,                     rx->nb_tau);
    GetPropF1("receiver.%d.nb_advtime", rx->id,                 rx->nb_advtime);
    GetPropF1("receiver.%d.nb_hang", rx->id,                    rx->nb_hang);
    GetPropF1("receiver.%d.nb_thresh", rx->id,                  rx->nb_thresh);
    GetPropI1("receiver.%d.nnr_model", rx->id,                  rx->nnr_model);
    GetPropF1("receiver.%d.nnr_floor", rx->id,                  rx->nnr_floor);
    GetPropF1("receiver.%d.nr4_reduction_amount", rx->id,       rx->nr4_reduction_amount);
    GetPropF1("receiver.%d.nr4_smoothing_factor", rx->id,       rx->nr4_smoothing_factor);
    GetPropF1("receiver.%d.nr4_whitening_factor", rx->id,       rx->nr4_whitening_factor);
    GetPropF1("receiver.%d.nr4_noise_rescale", rx->id,          rx->nr4_noise_rescale);
    GetPropF1("receiver.%d.nr4_post_threshold", rx->id,         rx->nr4_post_threshold);
    GetPropI1("receiver.%d.nr4_noise_scaling_type", rx->id,     rx->nr4_noise_scaling_type);
    GetPropI1("receiver.%d.deviation", rx->id,                  rx->deviation);
    GetPropI1("receiver.%d.squelch_enable", rx->id,             rx->squelch_enable);
    GetPropF1("receiver.%d.squelch", rx->id,                    rx->squelch);
    GetPropI1("receiver.%d.binaural", rx->id,                   rx->binaural);
    GetPropI1("receiver.%d.zoom", rx->id,                       rx->zoom);
    GetPropI1("receiver.%d.pan", rx->id,                        rx->pan);
    GetPropI1("receiver.%d.eq_enable", rx->id,                  rx->eq_enable);
    for (int i = 0; i < 3; i++) {
      GetPropI2("receiver.%d.notch[%d].enable", rx->id, i,      rx->multi_notch_enable[i]);
      GetPropF2("receiver.%d.notch[%d].center", rx->id, i,      rx->multi_notch_center[i]);
      GetPropF2("receiver.%d.notch[%d].width", rx->id, i,       rx->multi_notch_width[i]);
    }
    for (int i = 0; i < 11; i++) {
      GetPropF2("receiver.%d.eq_freq[%d]", rx->id, i,            rx->eq_freq[i]);
      GetPropF2("receiver.%d.eq_gain[%d]", rx->id, i,            rx->eq_gain[i]);
    }
  }
  // Sanity Checks
  if (n_adc == 1) { rx->adc = 0; }
}

void rx_reconfigure(RECEIVER *rx, int height) {
  int y = 0;
  //
  // Calculate the height of the panadapter (pheight) and the waterfall (wheight)
  // depending on whether only one or both are shown, and depending on the relative
  // waterfall height
  // CALL THIS ONLY with rx->display_mutex locked.
  //
  int pheight = height;
  int wheight = height;
  rx->height = height; // total height
  gtk_widget_set_size_request(rx->panel, rx->width, rx->height);
  t_print("%s: rx=%d width=%d height=%d\n", __func__, rx->id, rx->width, rx->height);
  if (rx->display_panadapter && rx->display_waterfall) {
    wheight = (rx->waterfall_percent * height) / 100;
    pheight = height - wheight;
  }
  if (rx->display_panadapter) {
    if (rx->panadapter == NULL) {
      t_print("%s: panadapter_init: width:%d height:%d\n", __func__, rx->width, pheight);
      rx_panadapter_init(rx, rx->width, pheight);
      gtk_fixed_put(GTK_FIXED(rx->panel), rx->panadapter, 0, y); // y=0 here always
    } else {
      // set the size
      gtk_widget_set_size_request(rx->panadapter, rx->width, pheight);
      // move the current one
      gtk_fixed_move(GTK_FIXED(rx->panel), rx->panadapter, 0, y);
    }
    y += pheight;
  } else {
    if (rx->panadapter != NULL) {
      gtk_container_remove(GTK_CONTAINER(rx->panel), rx->panadapter);
      rx->panadapter = NULL;
    }
  }
  if (rx->display_waterfall) {
    if (rx->waterfall == NULL) {
      t_print("%s: waterfall_init: width:%d height:%d\n", __func__, rx->width, wheight);
      waterfall_init(rx, rx->width, wheight);
      gtk_fixed_put(GTK_FIXED(rx->panel), rx->waterfall, 0, y); // y=0 if ONLY waterfall is present
    } else {
      // set the size
      t_print("%s: waterfall set_size_request: width:%d height:%d\n", __func__, rx->width, wheight);
      gtk_widget_set_size_request(rx->waterfall, rx->width, wheight);
      // move the current one
      gtk_fixed_move(GTK_FIXED(rx->panel), rx->waterfall, 0, y);
    }
  } else {
    if (rx->waterfall != NULL) {
      gtk_container_remove(GTK_CONTAINER(rx->panel), rx->waterfall);
      rx->waterfall = NULL;
    }
  }
  gtk_widget_show_all(rx->panel);
}

static int rx_update_display(gpointer data) {
  ASSERT_SERVER(0);
  RECEIVER *rx = (RECEIVER *)data;
  if (rx->displaying && rx->pixels > 0) {
    if (active_receiver == rx) {
      //
      // since rx->meter is used in other places as well (e.g. rigctl),
      // the value obtained from WDSP is best corrected HERE for
      // possible gain and attenuation
      //
      int id = rx->id;
      int b  = vfo[id].band;
      const BAND *band = band_get_band(b);
      int calib = rx_gain_calibration - band->gaincalib;
      rx_get_meter(rx);
      double level = rx->rxlvl;
      level += (double)calib + (double)adc[rx->adc].attenuation - adc[rx->adc].gain;
      if (filter_board == ALEX && rx->adc == 0) {
        level += (double)(10 * adc[0].alex_attenuation);
      }
      if (filter_board == CHARLY25 && rx->adc == 0) {
        level += (double)(12 * adc[0].alex_attenuation - 18 * (adc[0].preamp + adc[0].dither));
      }
      if (have_preamp && filter_board != CHARLY25) {
        level -= (double)(20 * adc[rx->adc].preamp);
      }
      rx->rxlvl = level;
      rxmeter_update(rx->fps, rx->rxlvl, vox_get_peak(), rx->curragc, rx->currout);
    }
    g_mutex_lock(&rx->display_mutex);
    rx_get_pixels(rx);
    if (rx->pixels_available || rx->analyzer_initializing) {
      rx->analyzer_initializing = 0;
      if (remoteclient.running) {
        send_rxspectrum(rx->id);
      }
      if (rx->display_panadapter) {
        rx_panadapter_update(rx);
      }
      if (rx->display_waterfall) {
        waterfall_update(rx);
      }
    }
    g_mutex_unlock(&rx->display_mutex);
    return TRUE;
  }
  return FALSE;
}

void rx_set_displaying(RECEIVER *rx) {
  ASSERT_SERVER();
  if (rx->displaying) {
    if (rx->update_timer_id > 0) {
      g_source_remove(rx->update_timer_id);
    }
    rx->update_timer_id = gdk_threads_add_timeout_full(G_PRIORITY_HIGH_IDLE, 1000 / rx->fps, rx_update_display, rx, NULL);
  } else {
    if (rx->update_timer_id > 0) {
      g_source_remove(rx->update_timer_id);
      rx->update_timer_id = 0;
    }
  }
}

static void rx_create_visual(RECEIVER *rx) {
  //
  // TODO: I do not see why we are using g_object_weak_ref() here, and put
  //       a strong reference in radio_create_visual() and in each RX/TX
  //       transition (before removing the RX panel from FIXED)
  //       One g_object_ref() here should be enough. This is
  //       the way it is done for the transmitter panel.
  //
  int y = 0;
  rx->panel = gtk_fixed_new();
  t_print("%s: RXid=%d width=%d height=%d %p\n", __func__, rx->id, rx->width, rx->height, rx->panel);
  g_object_weak_ref(G_OBJECT(rx->panel), rx_weak_notify, (gpointer)rx);
  gtk_widget_set_size_request (rx->panel, rx->width, rx->height);
  rx->panadapter = NULL;
  rx->waterfall = NULL;
  int height = rx->height;
  if (rx->display_waterfall) {
    height = height / 2;
  }
  rx_panadapter_init(rx, rx->width, height);
  t_print("%s: panadapter height=%d y=%d %p\n", __func__, height, y, rx->panadapter);
  g_object_weak_ref(G_OBJECT(rx->panadapter), rx_weak_notify, (gpointer)rx);
  gtk_fixed_put(GTK_FIXED(rx->panel), rx->panadapter, 0, y);
  y += height;
  if (rx->display_waterfall) {
    waterfall_init(rx, rx->width, height);
    t_print("%s: waterfall height=%d y=%d %p\n", __func__, height, y, rx->waterfall);
    g_object_weak_ref(G_OBJECT(rx->waterfall), rx_weak_notify, (gpointer)rx);
    gtk_fixed_put(GTK_FIXED(rx->panel), rx->waterfall, 0, y);
  }
  gtk_widget_show_all(rx->panel);
}

RECEIVER *rx_create_pure_signal_receiver(int id, int sample_rate, int width, int fps) {
  ASSERT_SERVER(NULL);
  //
  // For a PureSignal receiver, most parameters are not needed
  // so we fill the entire data with zeroes
  //
  RECEIVER *rx = g_new(RECEIVER, 1);
  if (!rx) {
    fatal_error("FATAL: cannot allocate PS-rx");
    return NULL;
  }
  memset (rx, 0, sizeof(RECEIVER));
  //
  // Setting the non-zero parameters.
  // a PS_TX_FEEDBACK receiver only needs and id and the iq_input_buffer (nothing else).
  // a PS_RX_FEEDBACK receiver needs an analyzer (for the MON button), and
  // it needs an alex_rx_antenna setting.
  //
  rx->id = id;
  rx->buffer_size = 1024;
  rx->iq_input_buffer = g_new(double, 2 * rx->buffer_size);
  if (id == PS_RX_FEEDBACK) {
    //
    // The analyzer is only used if
    // displaying the RX feedback samples (MON button in PS menu).
    //
    rx->adc = 0;
    rx_restore_state(rx);  // this may change the adc
    g_mutex_init(&rx->mutex);
    g_mutex_init(&rx->display_mutex);
    rx->sample_rate = sample_rate;
    rx->fps = fps;
    rx->width = width;
    rx->pixels = duplex ? 4 * tx_dialog_width : width;
    rx->pixel_samples = g_new(float, rx->pixels);
    //
    // These values (including fps) should match those of the TX display
    //
    rx->display_detector_mode = DISP_DET_PEAK;
    rx->display_average_time  = 120.0;
    rx->display_average_mode  = DISP_AVG_LOGRECURSIVE;
    rx_create_analyzer(rx);
    rx_set_detector(rx);
    rx_set_average(rx);
  }
  return rx;
}

void rx_create_remote(RECEIVER *rx) {
  //
  // receiver structure already setup via INFO_RECEIVER packet.
  // since everything is done on the "local" side, we only need
  // to set-up the panadapter
  //
  rx_create_visual(rx);
}

RECEIVER *rx_create_receiver(int id, int width, int height) {
  ASSERT_SERVER(NULL);
  t_print("%s: RXid=%d width=%d height=%d\n", __func__, id, width, height);
  RECEIVER *rx = g_new(RECEIVER, 1);
  if (!rx) {
    fatal_error("FATAL: cannot allocate rx");
    return NULL;
  }
  //
  // This is to guard against programming errors
  // (missing initializations)
  //
  memset(rx, 0, sizeof(RECEIVER));
  //
  rx->id = id;
  g_mutex_init(&rx->mutex);
  g_mutex_init(&rx->display_mutex);
  switch (id) {
  case 0:
    rx->adc = 0;
    break;
  default:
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
    case NEW_DEVICE_G2E:
      //
      // Assume a single adc for these devices.
      // If multiple Mecury cards are detected in old_protocol.c,
      // RX2 becomes associated with ADC2
      //
      rx->adc = 0;
      break;
    default:
      rx->adc = 1;
      break;
    }
  }
  rx->sample_rate = 48000;
  rx->resampler = NULL;
  rx->resample_input = NULL;
  rx->resample_output = NULL;
  if (device == SOAPYSDR_USB_DEVICE) {
    rx->sample_rate = radio->soapy.sample_rate;
    t_print("%s: RXid=%d sample_rate=%d\n", __func__, rx->id, rx->sample_rate);
  }
  //
  // For larger sample rates we could use a larger buffer_size, since then
  // the number of audio samples per batch is rather small. However, the buffer
  // size is not changed when the sample RX rate is changed, so we use an
  // "average" value here.
  //
  rx->buffer_size = 1024;
  rx->dsp_size = 2048;
  rx->fft_size = 2048;
  rx->low_latency = 0;
  rx->ZBfreq = 0;
  rx->ZBlevel = -200.0;
  rx->smetermode = DISP_SMETER_AVERAGE;
  rx->fps = 10;
  rx->update_timer_id = 0;
  rx->width = width;
  rx->afft_size = 16384;
  rx->height = height;
  rx->samples = 0;
  rx->displaying = 0;
  rx->display_panadapter = 1;
  rx->display_waterfall = 1;
  rx->panadapter_high = -40;
  rx->panadapter_low = -140;
  rx->panadapter_step = 20;
  rx->panadapter_peaks_on = 0;
  rx->panadapter_num_peaks = 3;
  rx->panadapter_ignore_range_divider = 20;
  rx->panadapter_hide_noise_filled = 1;
  rx->panadapter_peaks_in_passband_filled = 0;
  rx->waterfall_high = -40;
  rx->waterfall_low = -140;
  rx->waterfall_automatic = 1;
  rx->waterfall_percent = 25;
  rx->display_filled = 1;
  rx->display_gradient = 1;
  rx->display_detector_mode = DISP_DET_AVERAGE;
  rx->display_average_mode = DISP_AVG_LOGRECURSIVE;
  rx->display_average_time = 120.0;
  rx->volume = -20.0;
  rx->tci_volume = -20.0;
  rx->nb = 0;
  rx->nr = 0;
  rx->anf = 0;
  rx->anf_taps = 64;
  rx->anf_delay = 16;
  rx->anf_gain = -80.0;        // we use dB, that is 20*log10(WdspValue)
  rx->anf_leakage = -20.0;     // we use dB, that is 20*log10(WdspValue)
  rx->sam_sb_mode = 0;         // use both sidebands
  rx->fm_limiter = 0;
  rx->fm_limiter_gain = 10.0;  // This is already in dB in WDSP
  rx->snb = 0;
  rx->nr_agc = 1;
  rx->nr2_gain_method = 2;
  rx->nr2_npe_method = 0;
  rx->nr2_post = 0;
  rx->nr2_post_taper = 12;
  rx->nr2_post_nlevel = 15;
  rx->nr2_post_factor = 15;
  rx->nr2_post_rate = 5;
  rx->nr2_trained_threshold = -0.5; // Threshold if gain method is "Trained"
  rx->nr2_trained_t2 = 0.2;         // t2 value for trained threshold
  // New feature defaults
  rx->nbp_window        = 0;      // 4-term BH window
  rx->agc_automatic_gain = 0;
  rx->noise_floor = -120.0;
  rx->agc_custom_attack = 1;
  rx->agc_custom_decay  = 250;
  rx->agc_custom_hang   = 250;
  rx->agc_custom_slope  = 35;    // 3.5 dB slope (*10)
  //
  // It has been reported that the piHPSDR noise blankers do not function
  // satisfactorily. I could reproduce this after building an "impulse noise source"
  // into the HPSDR simulator, and also confirmed that a popular Windows SDR program
  // has much better NB/NB2 performance.
  //
  // Digging into it, I found these SDR programs used NB default parameters *very*
  // different from those recommended in the WDSP manual: slewtime, hangtime and advtime
  // default to 0.01 msec, and the threshold to 30 (which is internally multiplied with 0.165
  // to obtain the WDSP threshold parameter).
  //
  rx->nb_tau =     0.00001;       // Slew=0.01    in the DSP menu
  rx->nb_advtime = 0.00001;       // Lead=0.01    in the DSP menu
  rx->nb_hang =    0.00001;       // Lag=0.01     in the DSP menu
  rx->nb_thresh =  4.95;          // Threshold=30 in the DSP menu
  rx->nb2_mode = 0;               // Zero mode
  rx->nnr_model = 0;              // Standard
  rx->nnr_floor = -25.0;          // This is the default
  rx->nr4_reduction_amount = 10.0;
  rx->nr4_smoothing_factor = 20.0;
  rx->nr4_whitening_factor = 0.0;
  rx->nr4_noise_rescale = 2.0;
  rx->nr4_post_threshold = -3.0;
  rx->nr4_noise_scaling_type = 0;
  for (int i = 0; i < 3; i++ ) {
    rx->multi_notch_enable[i] = 0;
    rx->multi_notch_center[i] = 0.0;
  }
  rx->agc = AGC_MEDIUM;
  rx->agc_gain = 80.0;
  rx->agc_hang_threshold = 0.0;
  rx->local_audio = 0;
  rx->audio_handle = NULL;
  snprintf(rx->audio_name, sizeof(rx->audio_name), "NO AUDIO");
  rx->mute_when_not_active = 0;
  rx->audio_channel = STEREO;
  rx->squelch_enable = 0;
  rx->squelch = 0;
  rx->binaural = 0;
  rx->filter_high = 525;
  rx->filter_low = 275;
  rx->deviation = 2500;
  rx->mute_radio = 0;
  rx->zoom = 1;
  rx->pan = 0;
  rx->analyzer_initializing = 0;
  rx->eq_enable = 0;
  rx->eq_freq[0]  =     0.0;
  rx->eq_freq[1]  =    50.0;
  rx->eq_freq[2]  =   100.0;
  rx->eq_freq[3]  =   200.0;
  rx->eq_freq[4]  =   500.0;
  rx->eq_freq[5]  =  1000.0;
  rx->eq_freq[6]  =  1500.0;
  rx->eq_freq[7]  =  2000.0;
  rx->eq_freq[8]  =  2500.0;
  rx->eq_freq[9]  =  3000.0;
  rx->eq_freq[10] =  5000.0;
  rx->eq_gain[0]  = 0.0;
  rx->eq_gain[1]  = 0.0;
  rx->eq_gain[2]  = 0.0;
  rx->eq_gain[3]  = 0.0;
  rx->eq_gain[4]  = 0.0;
  rx->eq_gain[5]  = 0.0;
  rx->eq_gain[6]  = 0.0;
  rx->eq_gain[7]  = 0.0;
  rx->eq_gain[8]  = 0.0;
  rx->eq_gain[9]  = 0.0;
  rx->eq_gain[10] = 0.0;
  //
  // Overwrite all these values with data from the props file
  //
  rx_restore_state(rx);
  //
  // Guard against "old" entries
  //
  if (rx->pan > 100) { rx->pan = 0; }
  //
  // If this is the second receiver in P1, over-write sample rate
  // with that of the first  receiver. Different sample rates in
  // the props file may arise due to illegal hand editing or
  // firmware downgrade from P2 to P1. The same applies to
  // a LIMESDR with 2RX where we keep both receivers
  // at the same sample rate.
  //
  if ((protocol == ORIGINAL_PROTOCOL || have_lime) && id == 1) {
    rx->sample_rate = receiver[0]->sample_rate;
  }
  //
  // allocate buffers
  //
  rx->iq_input_buffer = g_new(double, 2 * rx->buffer_size);
  rx->pixels = width;
  rx->pixel_samples = g_new(float, rx->pixels);
  t_print("%s (after restore): id=%d local_audio=%d\n", __func__, rx->id, rx->local_audio);
  int scale = rx->sample_rate / 48000;
  rx->output_samples = rx->buffer_size / scale;
  rx->audio_output_buffer = g_new(double, 2 * rx->output_samples);
  t_print("%s: RXid=%d output_samples=%d audio_output_buffer=%p\n", __func__, rx->id, rx->output_samples,
          rx->audio_output_buffer);
  // setup wdsp for this receiver
  t_print("%s: RXid=%d after restore adc=%d\n", __func__, rx->id, rx->adc);
  t_print("%s: OpenChannel RXid=%d buffer_size=%d dsp_size=%d fft_size=%d sample_rate=%d\n",
          __func__,
          rx->id,
          rx->buffer_size,
          rx->dsp_size,
          rx->fft_size,
          rx->sample_rate);
  OpenChannel(rx->id,                     // channel
              rx->buffer_size,            // in_size
              rx->dsp_size,               // dsp_size
              rx->sample_rate,            // input_samplerate
              48000,                      // dsp rate
              48000,                      // output_samplerate
              0,                          // type (0=receive)
              1,                          // state (run)
              0.000, 0.025, 0.0, 0.010,   // DelayUp, SlewUp, DelayDown, SlewDown
              1);                         // Wait for data in fexchange0
  //
  // noise blankers
  //
  create_anbEXT(rx->id, 1, rx->buffer_size, rx->sample_rate, 0.0001, 0.0001, 0.0001, 0.05, 20);
  create_nobEXT(rx->id, 1, 0, rx->buffer_size, rx->sample_rate, 0.0001, 0.0001, 0.0001, 0.05, 20);
  //
  // If this is RX1, create DIVERSITY mixer
  //
  if (rx->id == 0) {
    rx->div0_input_buffer = g_new(double, 2 * rx->buffer_size);
    rx->div1_input_buffer = g_new(double, 2 * rx->buffer_size);
    create_divEXT(0, 1, 2, rx->buffer_size);  // id=0, run always, 2 channels to mix, 64 samples per chunk
    SetEXTDIVBuffsize(0, rx->buffer_size);
    SetEXTDIVOutput(0, 2);
    SetEXTDIVRun(0, 1);
    rx_set_div_ngp(div_norm, div_gain, div_phase);
  }
  //
  // Some WDSP settings that are never changed
  //
  SetRXABandpassRun(rx->id, 1);       // enable Bandbass
  SetRXAPanelRun(rx->id, 1);          // turn on RXA panel
  SetRXAPanelSelect(rx->id, 3);       // use both I and Q input
  //
  // Apply initial settings
  //
  rx_set_fm_limiter(rx);
  rx_set_sam_mode(rx);
  rx_set_fft_params(rx);  // This will adjust min notch width
  rx_set_noise(rx);
  rx_set_notch(rx);
  rx_set_offset(rx);
  rx_set_af_gain(rx);
  rx_set_af_binaural(rx);
  rx_set_equalizer(rx);
  rx_mode_changed(rx);   // this will call rx_filter_changed() as well
  rx_create_analyzer(rx);
  rx_set_detector(rx);
  rx_set_average(rx);
  rx_create_visual(rx);
  if (rx->local_audio) {
    if (audio_open_output(rx) < 0) {
      rx->local_audio = 0;
    }
  }
  // defer set_agc until here, otherwise the AGC threshold is not computed correctly
  rx_set_agc(rx);
  rx->txrxcount = 0;
  rx->txrxmax = 0;
  return rx;
}

void rx_change_adc(const RECEIVER *rx) {
  ASSERT_SERVER();
  schedule_high_priority();
  schedule_receive_specific();
}

void rx_set_frequency(RECEIVER *rx, long long f) {
  ASSERT_SERVER();
  int id = rx->id;
  //
  // update VFO frequency, and let rx_frequency_changed do the rest
  //
  if (vfo[id].ctun) {
    vfo[id].ctun_frequency = f;
  } else {
    vfo[id].frequency = f;
  }
  rx_frequency_changed(rx);
}

void rx_frequency_changed(RECEIVER *rx) {
  ASSERT_SERVER();
  int id = rx->id;
  if (vfo[id].ctun) {
    long long frequency = vfo[id].frequency;
    long long half = (long long)rx->sample_rate / 2LL;
    long long rx_low = vfo[id].ctun_frequency + rx->filter_low;
    long long rx_high = vfo[id].ctun_frequency + rx->filter_high;
    if (rx_low < frequency - half || rx_high > frequency + half) {
      //
      // Perhaps this is paranoia, but a "legal" VFO might turn
      // into an "illegal" when when reducing the sample rate,
      // thus narrowing the CTUN window.
      // If the "filter window" has left the CTUN range, CTUN is
      // reset such that the CTUN center frequency is placed at
      // the new frequency
      //
      t_print("%s: CTUN freq out of range\n", __func__);
      vfo[id].frequency = vfo[id].ctun_frequency;
    }
    //
    // Compute new offset
    //
    vfo[id].offset = vfo[id].ctun_frequency - vfo[id].frequency;
    if (vfo[id].rit_enabled) {
      vfo[id].offset += vfo[id].rit;
    }
  } else {
    //
    // This may be part of a CTUN ON->OFF transition
    //
    vfo[id].offset = 0;
    if (vfo[id].rit_enabled) {
      vfo[id].offset = vfo[id].rit;
    }
  }
  //
  // To make this bullet-proof, report the (possibly new) offset to WDSP
  // and send the (possibly changed) frequency to the radio in any case.
  //
  rx_set_offset(rx);
  switch (protocol) {
  case ORIGINAL_PROTOCOL:
    // P1 does this automatically
    break;
  case NEW_PROTOCOL:
    schedule_high_priority(); // send new frequency
    break;
  case SOAPYSDR_PROTOCOL:
#if SOAPYSDR
    soapy_protocol_set_rx_frequency(id);
#endif
    break;
  }
  rx->ZBfreq = 0LL;
}

void rx_set_sam_mode(const RECEIVER *rx) {
  if (radio_is_remote) {
    send_sam_mode(cl_sock_tcp, rx);
    return;
  }
  SetRXAAMDSBMode(rx->id, rx->sam_sb_mode);
}

void rx_filter_changed(RECEIVER *rx) {
  ASSERT_SERVER();
  rx_set_filter(rx);
  if (transmitter != NULL) {
    if ((transmitter->use_rx_filter && rx == active_receiver) || vfo_get_tx_mode() == modeFMN) {
      tx_set_filter(transmitter);
    }
  }
  //
  // TODO: Filter window has possibly moved outside CTUN range
  //
}

void rx_mode_changed(RECEIVER *rx) {
  ASSERT_SERVER();
  rx_set_mode(rx);
  rx_filter_changed(rx);
  rx_set_offset(rx);         // CW BFO offset
  //
  // The auto-phasing loop keeps its settings per group of modes, and this
  // is every route a mode can change by. RX0 only: that is the receiver
  // diversity combines into.
  //
  if (rx->id == 0) {
    diversity_auto_mode_changed(vfo[rx->id].mode);
  }
}

void rx_vfo_changed(RECEIVER *rx) {
  ASSERT_SERVER();
  //
  // Called when the VFO controlling rx has changed,
  // e.g. after a "swap VFO" action
  //
  rx_frequency_changed(rx);
  rx_mode_changed(rx);
}

//////////////////////////////////////////////////////////////////////////////////////
//
// rx_add_iq_samples (rx_add_div_iq_samples),  rx_full_buffer, and rx_process_buffer
// form the "RX engine".
//
//////////////////////////////////////////////////////////////////////////////////////

static void rx_process_buffer(RECEIVER *rx) {
  ASSERT_SERVER();
  //
  // CAPTURE/REPLAY scaling and unscaling:
  // -------------------------------------
  // Calculate (once for the whole batch of audio samples) the
  // factor necessary to scale and un-scale captured
  // audio.
  // The scaling factor assumes that the peak amplitude of
  // strong signals is about 0.8 (when using AGC and RX volume is 0 dB),
  // and scales then such that the peak amplitude is about 0.5.
  //
  // The factor "scale" is applied before storing captured data to make them good
  // microphone samples. The factor "unscale" is applied to stored capture data
  // to make them suitable for audio_write()
  //
  // As a result, the volume of "replayed" audio should match the volume
  // when it was recorded, and when cranking up (or down) the RX volume
  // slider during replay, the "replayed" audio becomes stronger
  // (or weaker)
  //
  double scale = 0.6 * pow(10.0, -0.05 * rx->volume);
#ifdef TCI
  double tciscale = pow(10.0, -0.05 * (rx->volume - rx->tci_volume));
#endif
  double unscale = 1.0 / scale;
  // Without DUPLEX; xmit will always be false.
  int xmit = isTransmitting;
#if 0
  //
  // print the "punch" of the RX audio. This is experimental code
  // for "measuring" CW audio peak filters
  //
  static double lvl = 0.0;
  double sum = 0.0;
  for (int i = 0; i < rx->output_samples; i++) {
    sum += rx->audio_output_buffer[i * 2] * rx->audio_output_buffer[i * 2];
    sum += rx->audio_output_buffer[(i * 2) + 1] * rx->audio_output_buffer[(i * 2) + 1];
  }
  lvl = 0.9 * lvl + (0.1 * sum) / rx->output_samples;
  t_print("RX lvl: %5.1f\n", 10.0 * log10(lvl));
#endif
  for (int i = 0; i < rx->output_samples; i++) {
    double left_sample = rx->audio_output_buffer[i * 2];
    double right_sample = rx->audio_output_buffer[(i * 2) + 1];
    if (rx == active_receiver) {
      //
      // If re-playing captured data locally, replace incoming
      // audio samples by captured data (active RX only)
      //
      if (capture_state == CAP_REPLAY) {
        if (capture_replay_pointer < capture_record_pointer) {
          left_sample = right_sample = unscale * capture_data[capture_replay_pointer++];
        } else {
          //
          // switching the state to REPLAY_DONE takes care that the
          // REPLAY switch is "pressed" only once
          capture_state = CAP_REPLAY_DONE;
          schedule_action(REPLAY, PRESSED, 0);
        }
      }
      //
      // If CAPTURing, record the audio samples *before*
      // manipulating them
      //
      if (capture_state == CAP_RECORDING) {
        if (capture_record_pointer < capture_max) {
          capture_data[capture_record_pointer++] = scale * left_sample;
        } else {
          // switching the state to RECORD_DONE takes care that the
          // CAPTURE switch is "pressed" only once
          capture_state = CAP_RECORD_DONE;
          schedule_action(CAPTURE, PRESSED, 0);
        }
      }
    }
    if (remoteclient.running) {
      remote_rxaudio(rx, left_sample);
    }
#ifdef TCI
    //
    // tciscale is calculated such that the TCI audio output level
    // does not depend on the RX AF-gain slider setting.
    // Since TCI is mostly used for communication with digimode
    // programs, we ship out before applying mute_rx or STEREO effects.
    //
    if (tci_audio_rx_active[rx->id]) {
      tci_audio_rx_sample(rx->id, tciscale * left_sample, tciscale * right_sample);
    }
#endif
    if (xmit && mute_rx_while_transmitting) {
      left_sample = 0.0;
      right_sample = 0.0;
    }
    if (rx->mute_radio || (rx != active_receiver && rx->mute_when_not_active)) {
      left_sample = 0.0;
      right_sample = 0.0;
    }
    switch (rx->audio_channel) {
    case STEREO:
      break;
    case LEFT:
      right_sample = 0.0;
      break;
    case RIGHT:
      left_sample = 0.0;
      break;
    }
    if (rx->local_audio) {
      audio_write(rx, left_sample, right_sample);
    }
    if (rx == active_receiver) {
      switch (protocol) {
      case ORIGINAL_PROTOCOL:
        old_protocol_audio_samples(left_sample, right_sample);
        break;
      case NEW_PROTOCOL:
        new_protocol_audio_samples(left_sample, right_sample);
        break;
      case SOAPYSDR_PROTOCOL:
        break;
      }
    }
  }
}

static void rx_full_buffer(RECEIVER *rx) {
  ASSERT_SERVER();
  int error;
  //t_print("%s: rx=%p\n",__func__,rx);
  //
  // rx->mutex is locked if a sample rate change is currently going on,
  // in this case we should not block the receiver thread
  //
  if (g_mutex_trylock(&rx->mutex)) {
    //
    // noise blanker works on original IQ samples with input sample rate
    //
    switch (rx->nb) {
    case 1:
      xanbEXT (rx->id, rx->iq_input_buffer, rx->iq_input_buffer);
      break;
    case 2:
      xnobEXT (rx->id, rx->iq_input_buffer, rx->iq_input_buffer);
      break;
    default:
      // do nothing
      break;
    }
    fexchange0(rx->id, rx->iq_input_buffer, rx->audio_output_buffer, &error);
    if (error != 0) {
      t_print("%s: id=%d fexchange0: error=%d\n", __func__, rx->id, error);
    }
    if (rx->displaying) {
      g_mutex_lock(&rx->display_mutex);
      Spectrum0(1, rx->id, 0, 0, rx->iq_input_buffer);
      g_mutex_unlock(&rx->display_mutex);
    }
    rx_process_buffer(rx);
    g_mutex_unlock(&rx->mutex);
  }
}

void rx_add_iq_samples(RECEIVER *rx, double i_sample, double q_sample) {
  ASSERT_SERVER();
  //
  // At the end of a TX/RX transition, txrxcount is set to zero,
  // and txrxmax to some suitable value.
  // Then, the first txrxmax RXIQ samples are "silenced"
  // This is necessary on systems where RX feedback samples
  // from cross-talk at the TRX relay arrive with some delay.
  //
  // If txrxmax is zero, no "silencing" takes place here,
  // this is the case for radios not showing this problem,
  // and generally if in CW mode or using duplex.
  //
  if (rx->txrxcount < rx->txrxmax) {
    i_sample = 0.0;
    q_sample = 0.0;
    rx->txrxcount++;
  }
  rx->iq_input_buffer[rx->samples * 2] = i_sample;
  rx->iq_input_buffer[(rx->samples * 2) + 1] = q_sample;
  rx->samples = rx->samples + 1;
  if (rx->samples >= rx->buffer_size) {
    rx_full_buffer(rx);
    rx->samples = 0;
  }
}

///////////////////////////////////////////////////////////////////
//
// DIVERSITY.
// This is fixed to "2 inputs  - 1 output"
//
///////////////////////////////////////////////////////////////////
//
// The WDSP diversity mixer is set up upon program start, and
// remains forever. It is just not used when not using diversity.
// The following functions is used to flush it. "Flushing" essentially
// means that subsequent updates of rotation parameters take effect
// immediately and are not slewed from previous ones.
//
void rx_flush_diversity() {
  flush_divEXT(0);
}

void rx_set_div_rot(double norm, double wr, double wi) {
  //
  // This sets the rotation parameters from Normalization,
  // and the Cos/Sin values
  //
  double Irotate[2], Qrotate[2];
  Irotate[0] = norm;
  Qrotate[0] = 0.0;
  Irotate[1] = norm*wr;
  Qrotate[1] = norm*wi;
  SetEXTDIVRotate(0, 2, Irotate, Qrotate);
}

void rx_set_div_ngp(double norm, double gain, double phase) {
  //
  // This re-calculates the rotation parameters from Normalization,
  // Gain and Phase
  //
  double Irotate[2], Qrotate[2];
  double amplitude = norm * pow(10.0, 0.05 * gain);
  double arg = phase * 0.017453292519943295769236907684886; // Pi/180;
  Irotate[0] = norm;
  Qrotate[0] = 0.0;
  Irotate[1] = amplitude * cos(arg);
  Qrotate[1] = amplitude * sin(arg);
  SetEXTDIVRotate(0, 2, Irotate, Qrotate);
}

void rx_add_div_iq_samples(double i0, double q0, double i1, double q1) {
  ASSERT_SERVER();
  //
  // Samples are put in the div0/div1 buffer of RX1. If these
  // buffers are filled, the mixer is run, and the resulting
  // "mixed" samples are delivered to RX1.
  // If RX2 is running and shares the buffer size with RX1,
  // the div1 samples are delivered to RX2.
  //
  RECEIVER *rx1 = receiver[0];

  if (rx1->txrxcount < rx1->txrxmax) {
    //
    // Silence the first IQ samples after a TX/RX transition
    //
    i0 = 0.0;
    q0 = 0.0;
    i1 = 0.0;
    q1 = 0.0;
    rx1->txrxcount++;
  }

  rx1->div0_input_buffer[2 * rx1->samples    ] = i0;
  rx1->div0_input_buffer[2 * rx1->samples + 1] = q0;
  rx1->div1_input_buffer[2 * rx1->samples    ] = i1;
  rx1->div1_input_buffer[2 * rx1->samples + 1] = q1;
  rx1->samples = rx1->samples + 1;
  if (rx1->samples >= rx1->buffer_size) {
    double *in[2] = {rx1->div0_input_buffer, rx1->div1_input_buffer};
    double Iauto[2], Qauto[2];
    switch (div_auto_mode) {
    case DIV_MANUAL:
      // do nothing
      break;
    case DIV_WDSP_FLOOR:
    case DIV_WDSP_NNR:
      // feed samples to WDSP "anull" instance, update rotations factors
      xanullEXT(0, rx1->buffer_size, in);
      GetEXTANULLWeights(0, Iauto, Qauto);
      SetEXTDIVRotate(0, 2, Iauto, Qauto);
      break;
    case DIV_AUTO_SUM:
    case DIV_AUTO_NULL:
    case DIV_AUTO_BEST:
      // feed samples to "auto div" instances, this takes care in the background of
      // updating the rotation parameters
      diversity_auto_sample(rx1->div0_input_buffer, rx1->div1_input_buffer, rx1->buffer_size);
    }
    xdivEXT(0, rx1->buffer_size,  in, rx1->iq_input_buffer);
    rx_full_buffer(rx1);
    rx1->samples = 0;
    if (receivers > 1) {
      //
      // Feed unmodified "secondary ADC" samples to RX2, if possible
      //
      RECEIVER *rx2 = receiver[1];
      if (rx1->buffer_size == rx2->buffer_size) {
        memcpy(rx2->iq_input_buffer, rx1->div1_input_buffer, 2 * sizeof(double) * rx2->buffer_size);
        rx2->samples = rx2->buffer_size;
        rx_full_buffer(rx2);
        rx2->samples = 0;
      } 
    }
  }
}

void rx_update_width(RECEIVER *rx) {
  //
  // This is called when the display width changes
  // CALL THIS ONLY with rx->display_mutex locked.
  //
  rx->pixels = rx->width;
  if (rx->pixel_samples != NULL) {
    g_free(rx->pixel_samples);
  }
  rx->pixel_samples = g_new(float, rx->pixels);
  if (!radio_is_remote) {
    rx_set_analyzer(rx);
  }
}

void rx_update_pan(RECEIVER *rx) {
  //
  // This is called when the pan value changes
  //
  if (radio_is_remote) {
    send_pan(cl_sock_tcp, rx);
  } else {
    rx_set_analyzer(rx);
  }
}

static void rx_adjust_pan(RECEIVER * rx) {
  //
  // This adjusts the pan value such that the
  // current RX frequency (both with and without CTUN) is
  // in the centre of the screen.
  //
  int id = rx->id;
  if (vfo[id].ctun && rx->zoom != 1) {
    int offset = (vfo[id].ctun_frequency - vfo[id].frequency) + rx->sample_rate / 2;
    double z = ((double)(offset * rx->zoom) / (double)rx->sample_rate - 0.5) / (double)(rx->zoom - 1);
    rx->pan = (int) (200.0 * z + 0.5) - 100;
  } else {
    rx->pan = 0;
  }
  g_idle_add(sliders_pan, GINT_TO_POINTER(100 + rx->id));
  if (radio_is_remote) {
    send_pan(cl_sock_tcp, rx);
  } else {
    rx_set_analyzer(rx);
  }
}

void rx_update_zoom(RECEIVER *rx) {
  //
  // This is called whenever rx->zoom changes,
  //
  g_idle_add(sliders_zoom, GINT_TO_POINTER(100  + rx->id));
  g_idle_add(ext_vfo_update, NULL);
  rx_adjust_pan(rx);
  if (radio_is_remote) {
    send_zoom(cl_sock_tcp, rx);
    return;
  }
  rx_set_analyzer(rx);
  //
  // re-calculate AGC line for panadapter since it depends on afft_size
  //
  GetRXAAGCThresh(rx->id, &rx->agc_thresh, (double)rx->afft_size, (double)rx->sample_rate);
}

void rx_set_filter(RECEIVER *rx) {
  ASSERT_SERVER();
  //
  // - set filter edges and deviation in rx
  // - determine on the use of the CW peak filter
  // - re-calc AGC since this depends on the filter width
  //
  int id = rx->id;
  int m = vfo[id].mode;
  FILTER *mode_filters = filters[m];
  const FILTER *filter = &mode_filters[vfo[id].filter]; // ignored in FMN
  int have_peak = 0;
  switch (m) {
  case modeCWL:
    rx->filter_low = -cw_keyer_sidetone_frequency + filter->low;
    rx->filter_high = -cw_keyer_sidetone_frequency + filter->high;
    have_peak = vfo[id].cwAudioPeakFilter;
    break;
  case modeCWU:
    rx->filter_low = cw_keyer_sidetone_frequency + filter->low;
    rx->filter_high = cw_keyer_sidetone_frequency + filter->high;
    have_peak = vfo[id].cwAudioPeakFilter;
    break;
  case  modeFMN:
    //
    // for FM filter edges are calculated from the deviation,
    // Using Carson's rule and assuming max. audio  freq  of 3000 Hz
    //
    rx->deviation = vfo[id].deviation;
    rx->filter_low = -(3000 + rx->deviation);
    rx->filter_high = (3000 + rx->deviation);
    break;
  default:
    rx->filter_low = filter->low;
    rx->filter_high = filter->high;
    break;
  }
  rx_set_deviation(rx);
  rx_set_bandpass(rx);
  rx_set_cw_peak(rx, have_peak, (double) cw_keyer_sidetone_frequency);
  rx_set_agc(rx);
  rx->ZBfreq = 0;
}

void rx_set_framerate(RECEIVER *rx) {
  ASSERT_SERVER();
  //
  // When changing the frame rate, the RX display update timer needs
  // be restarted, the averaging re-calculated, and the analyzer
  // parameter re-set
  //
  if (radio_is_remote) {
    return;
  }
  rx_set_displaying(rx);
  rx_set_average(rx);
  rx_set_analyzer(rx);
}

///////////////////////////////////////////////////////
//
// WDSP wrappers.
// Calls to WDSP functions above this line should be
// kept to a minimum, and in general a call to a WDSP
// function should only occur *once* in the program,
// at best in a wrapper.
//
////////////////////////////////////////////////////////

void rx_change_sample_rate(RECEIVER *rx, int sample_rate) {
  //
  // The auto-phasing FFT length is derived from the sample rate, so it has
  // to be rebuilt. Stop it before the rate changes under it.
  //
  if (rx->id == 0) {
    diversity_auto_stop();
  }

  //
  // If the sample rate decreases, a valid CTUN offset may become invalid
  //
  if (rx->sample_rate > sample_rate) {
    vfo_id_ctun_update(rx->id, 0);
    rx_adjust_pan(rx);
  }
  g_mutex_lock(&rx->mutex);
  rx->sample_rate = sample_rate;
  int scale = rx->sample_rate / 48000;
  rx->output_samples = rx->buffer_size / scale;
  t_print("%s: id=%d rate=%d scale=%d buffer_size=%d output_samples=%d\n", __func__, rx->id, sample_rate, scale,
          rx->buffer_size, rx->output_samples);
  if (!radio_is_remote) {
    schedule_receive_specific();
    //
    // In the old protocol, the RX_FEEDBACK sample rate is tied
    // to the radio's sample rate and therefore may vary.
    // Since there is no downstream WDSP receiver her, the only thing
    // we have to do here is to adapt the spectrum display of the
    // feedback and *must* then return (rx->id is not a WDSP channel!)
    //
    if (rx->id == PS_RX_FEEDBACK && protocol == ORIGINAL_PROTOCOL) {
      //rx->pixels = duplex ? 4 * tx_dialog_width : rx->width;
      //g_free(rx->pixel_samples);
      //rx->pixel_samples = g_new(float, rx->pixels);
      rx_set_analyzer(rx);
      t_print("%s: PS RX FEEDBACK: id=%d rate=%d buffer_size=%d output_samples=%d\n",
              __func__, rx->id, rx->sample_rate, rx->buffer_size, rx->output_samples);
      g_mutex_unlock(&rx->mutex);
      return;
    }
    //
    // re-calculate AGC line for panadapter since it depends on sample rate
    //
    GetRXAAGCThresh(rx->id, &rx->agc_thresh, (double)rx->afft_size, (double)rx->sample_rate);
    //
    // If the sample rate is reduced, the size of the audio output buffer must ber increased
    //
    if (rx->audio_output_buffer != NULL) {
      g_free(rx->audio_output_buffer);
    }
    rx->audio_output_buffer = g_new(double, 2 * rx->output_samples);
    rx_off(rx, 1);
    rx_set_analyzer(rx);
    SetInputSamplerate(rx->id, sample_rate);
    SetEXTANBSamplerate (rx->id, sample_rate);
    SetEXTNOBSamplerate (rx->id, sample_rate);
    if (protocol == SOAPYSDR_PROTOCOL) {
#ifdef SOAPYSDR
      soapy_protocol_change_rx_sample_rate(rx);
#endif
    }
    rx_on(rx);
  }
  g_mutex_unlock(&rx->mutex);
  t_print("%s: RXid=%d rate=%d buffer_size=%d output_samples=%d\n", __func__, rx->id, rx->sample_rate,
          rx->buffer_size, rx->output_samples);

  if (rx->id == 0) {
    diversity_auto_restart();
  }
}

void rx_close(const RECEIVER *rx) {
  ASSERT_SERVER();
  CloseChannel(rx->id);
}

void rx_get_pixels(RECEIVER *rx) {
  ASSERT_SERVER();
  int rc;
  GetPixels(rx->id, 0, rx->pixel_samples, &rc);
  rx->pixels_available = rc;
}

void rx_get_meter(RECEIVER *rx) {
  ASSERT_SERVER();
  double level;
  switch (rx->smetermode) {
  case DISP_SMETER_PEAK:
    level = GetRXAMeter(rx->id, RXA_S_PK);
    break;
  case DISP_SMETER_AVERAGE:
  default:
    level = GetRXAMeter(rx->id, RXA_S_AV);
    break;
  }
  rx->rxlvl = level;
  rx->curragc = -GetRXAMeter(rx->id, RXA_AGC_GAIN);
  rx->currout = GetRXAMeter(rx->id, RXA_AGC_AV);
  if (rx->agc == AGC_OFF) { rx->curragc = 0.0; }
  if (rx->agc == AGC_FIXED) { rx->curragc = rx->agc_gain; }
}

void rx_create_analyzer(RECEIVER *rx) {
  ASSERT_SERVER();
  //
  // After the analyzer has been created, its parameters
  // are set via rx_set_analyzer
  //
  int rc;
  XCreateAnalyzer(rx->id, &rc, 262144, 1, 1, NULL);
  if (rc != 0) {
    t_print("CreateAnalyzer failed for RXid=%d\n", rx->id);
  } else {
    rx_set_analyzer(rx);
  }
}

void rx_set_analyzer(RECEIVER *rx) {
  ASSERT_SERVER();
  //
  // The analyzer depends on the framerate (fps), the
  // number of pixels, and the sample rate, as well as the
  // buffer size (this is constant).
  // So rx_set_analyzer() has to be called whenever fps, pixels,
  // or sample_rate change in rx
  //
  int flp[] = {0};
  const double keep_time = 0.1;
  const int n_pixout = 1;
  const int spur_elimination_ffts = 1;
  const int data_type = 1;
  const double kaiser_pi = 14.0;
  double fscLin = 0;
  double fscHin = 0;
  const int stitches = 1;
  const int calibration_data_set = 0;
  const double span_min_freq = 0.0;
  const double span_max_freq = 0.0;
  const int clip = 0;
  const int window_type = 5;
  const int pixels = rx->pixels;
  int overlap;
  int max_w;
  if (rx->id == PS_RX_FEEDBACK) {
    //
    // RX FEEDBACK receiver:
    // Here we use a hard-wired zoom factor. We display exactly 24 kHz of the
    // spectrum thus have to clip off. The sample rate of this rx will
    // be about 192k (zoom = 8), so a fixed width of 16k is fine.
    //
    rx->afft_size = 16384;
    fscLin = rx->afft_size * (0.5 - 12000.0 / rx->sample_rate);
    fscHin = rx->afft_size * (0.5 - 12000.0 / rx->sample_rate);
  } else {
    //
    // determine clippings accordint to the Zoom/Pan values
    //
    rx->afft_size = rx->width * rx->zoom;
    //
    // For a screen width of 4k pixels, and zoom factor of 32,
    // this can go up to 128k. The program limits this to 256k
    //
    if (rx->afft_size <= 16384) {
      rx->afft_size = 16384;
    } else if (rx->afft_size <= 32768) {
      rx->afft_size = 32768;
    } else if (rx->afft_size <= 65536) {
      rx->afft_size = 65536;
    } else if (rx->afft_size <= 131072) {
      rx->afft_size = 131072;
    } else {
      rx->afft_size = 262144;
    }
    double zz = rx->afft_size * (1.0 - 1.0 / rx->zoom);
    double pl = 0.005 * (rx->pan + 100);
    double pr = 1.0 - pl;
    fscLin = pl * zz;
    fscHin = pr * zz;
    rx->cA  = rx->sample_rate * ((0.005 - 0.005 / rx->zoom) * (rx->pan + 100) - 0.5);
    rx->cB  = (double)rx->sample_rate / (double)(rx->width * rx->zoom); // Hz per pixel
    rx->cAp = 1.0 / rx->cB;
    rx->cBp = -rx->cA / rx->cB;
  }
  max_w = rx->afft_size + (int) min(keep_time * (double) rx->sample_rate,
                                    keep_time * (double) rx->afft_size * (double) rx->fps);
  overlap = (int)fmax(0.0, ceil(rx->afft_size - (double)rx->sample_rate / (double)rx->fps));
  SetAnalyzer(rx->id,
              n_pixout,
              spur_elimination_ffts,                // number of LO frequencies = number of ffts used in elimination
              data_type,                            // 0 for real input data (I only); 1 for complex input data (I & Q)
              flp,                                  // vector with one element for each LO frequency, 1 if high-side LO, 0 otherwise
              rx->afft_size,                        // size of the fft, i.e., number of input samples
              rx->buffer_size,                      // number of samples transferred for each OpenBuffer()/CloseBuffer()
              window_type,                          // integer specifying which window function to use
              kaiser_pi,                            // PiAlpha parameter for Kaiser window
              overlap,                              // number of samples each fft (other than the first) is to re-use from the previous
              clip,                                 // number of fft output bins to be clipped from EACH side of each sub-span
              fscLin,                               // number of bins to clip from low end of entire span
              fscHin,                               // number of bins to clip from high end of entire span
              pixels,                               // number of pixel values to return.  may be either <= or > number of bins
              stitches,                             // number of sub-spans to concatenate to form a complete span
              calibration_data_set,                 // identifier of which set of calibration data to use
              span_min_freq,                        // frequency at first pixel value
              span_max_freq,                        // frequency at last pixel value
              max_w                                 // max samples to hold in input ring buffers
             );
  //
  // The spectrum is normalized to a "bin width" of sample_rate / afft_size,
  // which is smaller than the frequency width of one pixel which is sample_rate / (width * zoom).
  //
  // A normalization to "1 pixel" is accomplished with the following two calls. Note the noise
  // floor then depends on the zoom factor (that is, the frequency width of one pixel)
  //
  // In effect, this "lifts" the spectrum (in dB) by 10*log10(afft_size/(width*zoom)).
  //
  // One can also normalise to 1 Hz,in the case the second parameter to SetDisplaySampleRate
  // must be (the true) rx->sample_rate, then WDSP adds 10*log10(afft_size/sample_rate) which
  // normally means the spectrum is down-shifted quite a bit.
  //
  if (rx->id != PS_RX_FEEDBACK) {
    SetDisplayNormOneHz(rx->id, 0, 1);
    SetDisplaySampleRate(rx->id, rx->width * rx->zoom);
  }
  rx->analyzer_initializing = 1;
}

void rx_off(const RECEIVER *rx, int wait) {
  ASSERT_SERVER();
  //
  // switch receiver OFF.
  // if (wait)  wait until slew-down completed; else return immediately
  //
  SetChannelState(rx->id, 0, wait);
}

void rx_on(const RECEIVER *rx) {
  ASSERT_SERVER();
  // switch receiver ON
  SetChannelState(rx->id, 1, 0);
}

void rx_set_af_binaural(const RECEIVER *rx) {
  if (radio_is_remote) {
    send_afbinaural(cl_sock_tcp, rx);
    return;
  }
  SetRXAPanelBinaural(rx->id, rx->binaural);
}

void rx_set_af_gain(const RECEIVER *rx) {
  int id = rx->id;
  if (radio_is_remote) {
    send_volume(cl_sock_tcp, id, rx->volume);
    return;
  }
  //
  // volume is in dB from 0 ... -40 and this is
  // converted to  an amplitude from 0 ... 1.
  //
  // volume < -39.5  ==> amplitude = 0
  // volume >   0.0  ==> amplitude = 1
  //
  double volume = rx->volume;
  double amplitude;
  if (volume <= -39.5) {
    amplitude = 0.0;
  } else if (volume > 0.0) {
    amplitude = 1.0;
  } else {
    amplitude = pow(10.0, 0.05 * volume);
  }
  SetRXAPanelGain1 (id, amplitude);
  //
  // Update mode settings, if this is RX1
  //
  if (id == 0) {
    int mode = vfo[id].mode;
    RXTXprofile[mode].rx.volume = rx->volume;
    profiles_copy_rxtxprofile(mode);
  }
}

void rx_set_agc(RECEIVER *rx) {
  if (radio_is_remote) {
    send_agc(cl_sock_tcp, rx);
    return;
  }
  //
  // Apply the AGC settings stored in rx.
  // Calculate new AGC and "hang" line levels
  // and store these in rx.
  //
  int id = rx->id;
  switch (rx->agc) {
  case AGC_OFF:
    SetRXAAGCFixed(id, 0.0);
    SetRXAAGCMode(id, 0);
    break;
  case AGC_LONG:
    SetRXAAGCAttack(id, 2);
    SetRXAAGCHang(id, 2000);
    SetRXAAGCDecay(id, 2000);
    SetRXAAGCHangThreshold(id, rx->agc_hang_threshold);
    SetRXAAGCSlope(id, 35);
    SetRXAAGCTop(id, rx->agc_gain);
    SetRXAAGCMode(id, 5);
    break;
  case AGC_SLOW:
    SetRXAAGCAttack(id, 2);
    SetRXAAGCHang(id, 1000);
    SetRXAAGCDecay(id, 500);
    SetRXAAGCHangThreshold(id, rx->agc_hang_threshold);
    SetRXAAGCSlope(id, 35);
    SetRXAAGCTop(id, rx->agc_gain);
    SetRXAAGCMode(id, 5);
    break;
  case AGC_MEDIUM:
    SetRXAAGCAttack(id, 2);
    SetRXAAGCHang(id, 0);
    SetRXAAGCDecay(id, 250);
    SetRXAAGCHangThreshold(id, 0);
    SetRXAAGCSlope(id, 35);
    SetRXAAGCTop(id, rx->agc_gain);
    SetRXAAGCMode(id, 5);
    break;
  case AGC_FAST:
    SetRXAAGCAttack(id, 2);
    SetRXAAGCHang(id, 0);
    SetRXAAGCDecay(id, 50);
    SetRXAAGCHangThreshold(id, 0);
    SetRXAAGCSlope(id, 35);
    SetRXAAGCTop(id, rx->agc_gain);
    SetRXAAGCMode(id, 5);
    break;
  case AGC_CUSTOM:
    SetRXAAGCAttack(id, rx->agc_custom_attack);
    SetRXAAGCHang(id, rx->agc_custom_hang);
    SetRXAAGCDecay(id, rx->agc_custom_decay);
    SetRXAAGCHangThreshold(id, rx->agc_hang_threshold);
    SetRXAAGCSlope(id, rx->agc_custom_slope);
    SetRXAAGCTop(id, rx->agc_gain);
    SetRXAAGCMode(id, 5);
    break;
  case AGC_FIXED:
    SetRXAAGCFixed(id, rx->agc_gain);
    SetRXAAGCMode(id, 0);
    break;
  }
  //
  // Recalculate the "panadapter" AGC line positions.
  //
  GetRXAAGCHangLevel(id, &rx->agc_hang);
  GetRXAAGCThresh(id, &rx->agc_thresh, (double)rx->afft_size, (double)rx->sample_rate);
  //
  // Update mode settings, if this is RX1
  //
  if (id == 0) {
    int mode = vfo[id].mode;
    RXTXprofile[mode].rx.agc = rx->agc;
    RXTXprofile[mode].rx.agc_custom_attack = rx->agc_custom_attack;
    RXTXprofile[mode].rx.agc_custom_decay  = rx->agc_custom_decay;
    RXTXprofile[mode].rx.agc_custom_hang   = rx->agc_custom_hang;
    RXTXprofile[mode].rx.agc_custom_slope  = rx->agc_custom_slope;
    profiles_copy_rxtxprofile(mode);
  }
  if (remoteclient.running) {
    //
    // Send AGC data to the client. This data includes updated "hang" and
    // "thresh" levels.
    // If "AGC automatic gain" is active, the client is informed about the
    // new AGC gain value.
    //
    send_agc(remoteclient.sock_tcp,  rx);
  }
}

void rx_set_average(const RECEIVER *rx) {
  ASSERT_SERVER();
  //
  // avgmode refers to the _display_enum, while
  // wdspmode reflects the internal encoding in WDSP
  //
  int wdspmode;
  double t = 0.001 * rx->display_average_time;
  double display_avb = exp(-1.0 / ((double)rx->fps * t));
  int display_average = max(2, (int)fmin(60, (double)rx->fps * t));
  SetDisplayAvBackmult(rx->id, 0, display_avb);
  SetDisplayNumAverage(rx->id, 0, display_average);
  switch (rx->display_average_mode) {
  case DISP_AVG_NONE:
    wdspmode = AVERAGE_MODE_NONE;
    break;
  case DISP_AVG_RECURSIVE:
    wdspmode = AVERAGE_MODE_RECURSIVE;
    break;
  case DISP_AVG_LOGRECURSIVE:
  default:
    wdspmode = AVERAGE_MODE_LOG_RECURSIVE;
    break;
  case DISP_AVG_TIMEWINDOW:
    wdspmode = AVERAGE_MODE_TIME_WINDOW;
    break;
  }
  //
  // I observed artifacts when changing the mode from "Log Recursive"
  // to "Time Window", so I generally switch to NONE first, and then
  // to the target averaging mode
  //
  SetDisplayAverageMode(rx->id, 0, AVERAGE_MODE_NONE);
  usleep(50000);
  SetDisplayAverageMode(rx->id, 0, wdspmode);
}

void rx_set_bandpass(const RECEIVER *rx) {
  ASSERT_SERVER();
  RXASetPassband(rx->id, (double)rx->filter_low, (double)rx->filter_high);
}

void rx_set_cw_peak(const RECEIVER *rx, int apf, double freq) {
  ASSERT_SERVER();
  //
  // If apf is zero, this means "no peak filter", otherwise the filter
  // with internal WDSP number (apf-1) is used:
  //
  //   apf    |
  // ---------+------------------
  //    1     | Double-Pole (FIR)
  //    2     | Matched     (FIR)
  //    3     | Gaussian    (FIR)
  //    4     | BiQuad      (IIR)
  //
  // We only use a fraction of the width of the main IF filter, but limit this
  //
  if (apf > 0) {
    double width, gain;
    //
    // Adjust zero-offset gain to +3 dB, and make
    // the width of the APF "fit" to the width of
    // the main filter. The nominal width is chosen
    // such that the "10 dB width" of the peak filter
    // is one third of the nominal filter width.
    //
    switch (apf) {
    case 1:
      // Double pole
      width = 0.19 * (rx->filter_high - rx->filter_low);
      if (width < 20.0) { width = 20.0; }
      gain = 2.00;
      break;
    case 2:
      // Matched
      width = 0.27 * (rx->filter_high - rx->filter_low);
      if (width < 15.0) { width = 15.0; }
      gain = 1.41;
      break;
    case 3:
      // Gaussian
      width = 0.26 * (rx->filter_high - rx->filter_low);
      if (width < 15.0) { width = 15.0; }
      gain = 1.41;
      break;
    case 4:
      // BiQuad
      width = 0.175 * (rx->filter_high - rx->filter_low);
      if (width < 25.0) { width = 25.0; }
      gain = 1.41;
      break;
    default:
      // Unknown APF
      width = 0.25 * (rx->filter_high - rx->filter_low);
      if (width < 25.0) { width = 25.0; }
      gain = 1.41;
      break;
    }
    SetRXASPCWSelection(rx->id, apf - 1);
    SetRXASPCWFreq(rx->id, freq);
    SetRXASPCWBandwidth(rx->id, width);
    SetRXASPCWGain(rx->id, gain);
    SetRXASPCWRun(rx->id, 1);
  } else {
    SetRXASPCWRun(rx->id, 0);
  }
}

void rx_set_detector(const RECEIVER *rx) {
  ASSERT_SERVER();
  //
  // Apply display detector mode stored in rx
  //
  int wdspmode;
  switch (rx->display_detector_mode) {
  case DISP_DET_PEAK:
    wdspmode = DETECTOR_MODE_PEAK;
    break;
  case DISP_DET_AVERAGE:
  default:
    wdspmode = DETECTOR_MODE_AVERAGE;
    break;
  case DISP_DET_ROSENFELL:
    wdspmode = DETECTOR_MODE_ROSENFELL;
    break;
  case DISP_DET_SAMPLEHOLD:
    wdspmode = DETECTOR_MODE_SAMPLE;
    break;
  }
  SetDisplayDetectorMode(rx->id, 0, wdspmode);
}

void rx_set_deviation(const RECEIVER *rx) {
  ASSERT_SERVER();
  SetRXAFMDeviation(rx->id, (double)rx->deviation);
}

void rx_set_fm_limiter(const RECEIVER *rx) {
  ASSERT_SERVER();
  if (radio_is_remote) {
    send_fm_limiter(cl_sock_tcp, rx);
    return;
  }
  int id = rx->id;
  SetRXAFMLimRun(id,  rx->fm_limiter);
  SetRXAFMLimGain(id, rx->fm_limiter_gain);
  //
  // Update mode settings, if this is RX1
  //
  if (id == 0) {
    int mode = vfo[id].mode;
    RXTXprofile[mode].rx.fm_limiter = rx->fm_limiter;
    RXTXprofile[mode].rx.fm_limiter_gain = rx->fm_limiter_gain;
    profiles_copy_rxtxprofile(mode);
  }
}

void rx_capture_start(const RECEIVER *rx) {
  ASSERT_SERVER();
  //
  // Turn OFF equalizer, but leave RXTXprofile and RX
  // data structure unaffected.
  //
  SetRXAEQRun(rx->id, 0);
}

void rx_capture_end(const RECEIVER *rx) {
  ASSERT_SERVER();
  //
  // Restore equalizer setting from RX data
  //
  SetRXAEQRun(rx->id, rx->eq_enable);
}

void rx_set_equalizer(RECEIVER *rx) {
  if (radio_is_remote) {
    send_eq(cl_sock_tcp, rx->id);
    return;
  }
  if (rx->id == 0) {
    int mode = vfo[rx->id].mode;
    RXTXprofile[mode].rx.en_eq = rx->eq_enable;
    for (int i = 0; i < 11; i++) {
      RXTXprofile[mode].rx.eq_freq[i] = rx->eq_freq[i];
      RXTXprofile[mode].rx.eq_gain[i] = rx->eq_gain[i];
    }
    profiles_copy_rxtxprofile(mode);
  }
  g_idle_add(ext_vfo_update, NULL);
  //
  // Apply the equaliser parameters stored in rx
  //
  SetRXAEQProfile(rx->id, 10, rx->eq_freq, rx->eq_gain);
  SetRXAEQRun(rx->id, rx->eq_enable);
}

void rx_set_fft_params(RECEIVER *rx) {
  if (radio_is_remote) {
    send_rx_fft(cl_sock_tcp, rx);
    return;
  }
  RXASetNC(rx->id, rx->fft_size);
  RXASetMP(rx->id, rx->low_latency);
  RXANBPSetWindow(rx->id, rx->nbp_window);
  //
  // Increase notch widths if they are too small
  //
  double w;
  RXANBPSetAutoIncrease(rx->id, 1);
  RXANBPGetMinNotchWidth(rx->id, &w);
  w = 25.0 * round(w * 0.04);
  rx->notch_min_width = w;
  for (int i = 0; i < 3; i++) {
    if (rx->multi_notch_width[i] < rx->notch_min_width) {
      rx->multi_notch_width[i] = rx->notch_min_width;
    }
  }
  rx_set_notch(rx);
}

void rx_set_mode(const RECEIVER *rx) {
  ASSERT_SERVER();
  //
  // Change the  mode of a running receiver according to what it stored
  // in its controlling VFO. When changing the mode and using NNR,
  // re-specify model as needed
  //
  int mode = vfo[rx->id].mode;

  if ((rx->nr == 3) && (mode == modeCWU || mode == modeCWL)) {
    (void) SetRXANNRModel(rx->id,         rx->nnr_model+2);
  } else {
    (void) SetRXANNRModel(rx->id,         rx->nnr_model);
  }

  SetRXAMode(rx->id, mode);
  rx_set_squelch(rx);
}

void rx_set_notch(const RECEIVER *rx) {
  int notch = 0;
  int num;
  if (radio_is_remote) {
    send_notch(cl_sock_tcp, rx);
    return;
  }
  for (int i = 0; i < 3; i++) { notch |= rx->multi_notch_enable[i]; }
  if (notch) {
    //
    // This only happens in the first call of this receiver:
    // if there are less than 3 notches, increase number of notches to 3
    //
    RXANBPGetNumNotches(rx->id, &num);
    if (num < 3) {
      for (int i = num; i < 3; i++) { RXANBPAddNotch(rx->id, i, 0.0, 50.0, 0); }
    }
    //
    // Set enable/center/width
    //
    for (int i = 0; i < 3; i++) {
      RXANBPEditNotch(rx->id, i, rx->multi_notch_center[i], rx->multi_notch_width[i],
                      rx->multi_notch_enable[i]);
    }
  }
  // global enable/disable flag
  RXANBPSetNotchesRun(rx->id, notch);
}

void rx_set_noise(const RECEIVER *rx) {
  if (radio_is_remote) {
    send_noise(cl_sock_tcp, rx);
    return;
  }
  if (rx->id == 0) {
    int mode = vfo[rx->id].mode;
    RXTXprofile[mode].rx.nr = rx->nr;
    RXTXprofile[mode].rx.nb = rx->nb;
    RXTXprofile[mode].rx.anf = rx->anf;
    RXTXprofile[mode].rx.anf_taps = rx->anf_taps;
    RXTXprofile[mode].rx.anf_delay = rx->anf_delay;
    RXTXprofile[mode].rx.anf_gain = rx->anf_gain;
    RXTXprofile[mode].rx.anf_leakage = rx->anf_leakage;
    RXTXprofile[mode].rx.snb = rx->snb;
    RXTXprofile[mode].rx.nr_agc = rx->nr_agc;
    RXTXprofile[mode].rx.nb2_mode = rx->nb2_mode;
    RXTXprofile[mode].rx.nr2_gain_method = rx->nr2_gain_method;
    RXTXprofile[mode].rx.nr2_npe_method = rx->nr2_npe_method;
    RXTXprofile[mode].rx.nr2_trained_threshold = rx->nr2_trained_threshold;
    RXTXprofile[mode].rx.nr2_trained_t2 = rx->nr2_trained_t2;
    RXTXprofile[mode].rx.nr2_post = rx->nr2_post;
    RXTXprofile[mode].rx.nr2_post_taper = rx->nr2_post_taper;
    RXTXprofile[mode].rx.nr2_post_nlevel = rx->nr2_post_nlevel;
    RXTXprofile[mode].rx.nr2_post_factor = rx->nr2_post_factor;
    RXTXprofile[mode].rx.nr2_post_rate = rx->nr2_post_rate;
    RXTXprofile[mode].rx.nb_tau = rx->nb_tau;
    RXTXprofile[mode].rx.nb_advtime = rx->nb_advtime;
    RXTXprofile[mode].rx.nb_hang = rx->nb_hang;
    RXTXprofile[mode].rx.nb_thresh = rx->nb_thresh;
    RXTXprofile[mode].rx.nnr_model = rx->nnr_model;
    RXTXprofile[mode].rx.nnr_floor = rx->nnr_floor;
    RXTXprofile[mode].rx.nr4_reduction_amount = rx->nr4_reduction_amount;
    RXTXprofile[mode].rx.nr4_smoothing_factor = rx->nr4_smoothing_factor;
    RXTXprofile[mode].rx.nr4_whitening_factor = rx->nr4_whitening_factor;
    RXTXprofile[mode].rx.nr4_noise_rescale = rx->nr4_noise_rescale;
    RXTXprofile[mode].rx.nr4_post_threshold = rx->nr4_post_threshold;
    RXTXprofile[mode].rx.nr4_noise_scaling_type = rx->nr4_noise_scaling_type;
    profiles_copy_rxtxprofile(mode);
  }
  g_idle_add(ext_vfo_update, NULL);
  int mode = vfo[rx->id].mode;
  //
  // Note NB and NB2 are done "outside WDSP", that is
  // before the IQ samples enter further processing
  //
  SetEXTANBTau(rx->id,                  rx->nb_tau);
  SetEXTANBHangtime(rx->id,             rx->nb_hang);
  SetEXTANBAdvtime(rx->id,              rx->nb_advtime);
  SetEXTANBThreshold(rx->id,            rx->nb_thresh);
  SetEXTANBRun(rx->id,                  (rx->nb == 1));
  //
  // NB2
  //
  SetEXTNOBMode(rx->id,                 rx->nb2_mode);
  SetEXTNOBTau(rx->id,                  rx->nb_tau);
  SetEXTNOBHangtime(rx->id,             rx->nb_hang);
  SetEXTNOBAdvtime(rx->id,              rx->nb_advtime);
  SetEXTNOBThreshold(rx->id,            rx->nb_thresh);
  SetEXTNOBRun(rx->id,                  (rx->nb == 2));
  //
  // Disable the four noise-reduction engines
  // before updating their parameters.
  //
  SetRXAANRRun(rx->id, 0);
  SetRXAEMNRRun(rx->id, 0);
  SetRXANNRRun(rx->id, 0);
  SetRXASBNRRun(rx->id, 0);
  //
  // NR
  //
  SetRXAANRVals(rx->id,                 64, 16, 16e-4, 10e-7);
  SetRXAANRPosition(rx->id,             rx->nr_agc);
  //
  // NR2
  //
  SetRXAEMNRPosition(rx->id,            rx->nr_agc);
  SetRXAEMNRgainMethod(rx->id,          rx->nr2_gain_method);
  SetRXAEMNRnpeMethod(rx->id,           rx->nr2_npe_method);
  SetRXAEMNRtrainZetaThresh(rx->id,     rx->nr2_trained_threshold);
  SetRXAEMNRtrainT2(rx->id,             rx->nr2_trained_t2);
  SetRXAEMNRpost2Taper (rx->id,         rx->nr2_post_taper);
  SetRXAEMNRpost2Nlevel(rx->id,         (double) rx->nr2_post_nlevel);
  SetRXAEMNRpost2Factor(rx->id,         (double) rx->nr2_post_factor);
  SetRXAEMNRpost2Rate(rx->id,           (double) rx->nr2_post_rate);
  SetRXAEMNRaeRun(rx->id,               1); // ArtifactElminiation *always* ON
  SetRXAEMNRpost2Run(rx->id,            rx->nr2_post);
  //
  // NNR
  //
  SetRXANNRMaskFloor(rx->id,            rx->nnr_floor);
  //
  // piHPSDR lets the use choose between the "Default" and "Premium" model only
  // and automatically switches to the CW NNR models when doing CW
  //
  if (mode == modeCWU || mode == modeCWL) {
    (void) SetRXANNRModel(rx->id,         rx->nnr_model+2);
  } else {
    (void) SetRXANNRModel(rx->id,         rx->nnr_model);
  }
  //
  // NR4
  //
  SetRXASBNRreductionAmount(rx->id,     rx->nr4_reduction_amount);
  SetRXASBNRsmoothingFactor(rx->id,     rx->nr4_smoothing_factor);
  SetRXASBNRwhiteningFactor(rx->id,     rx->nr4_whitening_factor);
  SetRXASBNRnoiseRescale(rx->id,        rx->nr4_noise_rescale);
  SetRXASBNRpostFilterThreshold(rx->id, rx->nr4_post_threshold);
  SetRXASBNRnoiseScalingType(rx->id,    rx->nr4_noise_scaling_type);
  SetRXASBNRPosition(rx->id,            rx->nr_agc);
  //
  // Enable exactly the selected noise-reduction engine.
  //
  switch (rx->nr) {
  case 1:
    SetRXAANRRun(rx->id, 1);
    break;
  case 2:
    SetRXAEMNRRun(rx->id, 1);
    break;
  case 3:
    SetRXANNRRun(rx->id, 1);
    break;
  case 4:
    SetRXASBNRRun(rx->id, 1);
    break;
  default:
    // no NR selected
    break;
  }
  //
  // ANF
  //
  SetRXAANFRun(rx->id,                  rx->anf);
  SetRXAANFTaps(rx->id,                 rx->anf_taps);
  SetRXAANFDelay(rx->id,                rx->anf_delay);
  SetRXAANFGain(rx->id,                 pow(10.0, 0.05 * rx->anf_gain));
  SetRXAANFLeakage(rx->id,              pow(10.0, 0.05 * rx->anf_leakage));
  SetRXAANFPosition(rx->id,             rx->nr_agc);
  //
  // SNB
  //
  SetRXASNBARun(rx->id,                 rx->snb);
}

void rx_set_offset(const RECEIVER *rx) {
  ASSERT_SERVER();
  int id = rx->id;
  int mode = vfo[id].mode;
  long long offset = vfo[id].offset;
  //
  // CW BFO offset is done HERE.
  //
  if (mode == modeCWU) {
    offset -= cw_keyer_sidetone_frequency;
  } else if (mode == modeCWL) {
    offset += cw_keyer_sidetone_frequency;
  }
  //
  // CW mode, RIT, and CTUN all lead to non-zero offset
  //
  if (offset == 0) {
    SetRXAShiftFreq(rx->id, (double)offset);
    RXANBPSetShiftFrequency(rx->id, (double)offset);
    SetRXAShiftRun(rx->id, 0);
  } else {
    SetRXAShiftFreq(rx->id, (double)offset);
    RXANBPSetShiftFrequency(rx->id, (double)offset);
    SetRXAShiftRun(rx->id, 1);
  }
}

void rx_set_squelch(const RECEIVER *rx) {
  if (radio_is_remote) {
    send_squelch(cl_sock_tcp, rx->id, rx->squelch_enable, rx->squelch);
    return;
  }
  int mode = vfo[rx->id].mode;
  if (rx->id == 0) {
    RXTXprofile[mode].rx.squelch_enable = rx->squelch_enable;
    RXTXprofile[mode].rx.squelch        = rx->squelch;
    profiles_copy_rxtxprofile(mode);
  }
  //
  // This applies the squelch mode stored in rx
  //
  double value;
  int    fm_squelch = 0;
  int    am_squelch = 0;
  int    voice_squelch = 0;
  //
  // the "slider" value goes from 0 (no squelch) to 100 (fully engaged)
  // and has to be mapped to
  //
  // AM    squelch:   -160.0 ... 0.00 dBm  linear interpolation
  // FM    squelch:      1.0 ... 0.01      expon. interpolation
  // Voice squelch:      0.0 ... 0.75      linear interpolation
  //
  switch (mode) {
  case modeAM:
  case modeSAM:
  // My personal experience is that "Voice squelch" is of very
  // little use  when doing CW (this may apply to "AM squelch", too).
  case modeCWU:
  case modeCWL:
    //
    // Use AM squelch
    //
    value = ((rx->squelch / 100.0) * 160.0) - 160.0;
    SetRXAAMSQThreshold(rx->id, value);
    am_squelch = rx->squelch_enable;
    break;
  case modeLSB:
  case modeUSB:
  case modeDSB:
    //
    // Use Voice squelch (new in WDSP 1.21)
    //
    value = 0.0075 * rx->squelch;
    voice_squelch = rx->squelch_enable;
    SetRXASSQLThreshold(rx->id, value);
    SetRXASSQLTauMute(rx->id, 0.1);
    SetRXASSQLTauUnMute(rx->id, 0.1);
    break;
  case modeFMN:
    //
    // Use FM squelch
    //
    value = pow(10.0, -2.0 * rx->squelch / 100.0);
    SetRXAFMSQThreshold(rx->id, value);
    fm_squelch = rx->squelch_enable;
    break;
  default:
    // no squelch for digital and other modes
    // (this can be discussed).
    break;
  }
  //
  // activate the desired squelch, and deactivate
  // all others
  //
  SetRXAAMSQRun(rx->id, am_squelch);
  SetRXAFMSQRun(rx->id, fm_squelch);
  SetRXASSQLRun(rx->id, voice_squelch);
}

