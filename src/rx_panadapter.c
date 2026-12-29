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
#include <gdk/gdk.h>
#include <math.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <semaphore.h>
#include <arpa/inet.h>

#include "actions.h"
#include "agc.h"
#include "appearance.h"
#include "band.h"
#include "client_server.h"
#include "discovered.h"
#include "diversity_auto.h"
#include "dxcluster_popup.h"
#include "gpio.h"
#include "message.h"
#include "mode.h"
#include "rade_correlator.h"
#include "radio.h"
#ifdef USBOZY
  #include "ozyio.h"
#endif
#include "receiver.h"
#include "rx_panadapter.h"
#include "theme.h"
#include "transmitter.h"
#include "vfo.h"

/* Create a new surface of the appropriate size to store our scribbles */
static gboolean panadapter_configure_event_cb (GtkWidget *widget, GdkEventConfigure *event, gpointer data) {
  RECEIVER *rx = (RECEIVER *)data;
  int mywidth = gtk_widget_get_allocated_width (widget);
  int myheight = gtk_widget_get_allocated_height (widget);
  if (rx->panadapter_surface) {
    cairo_surface_destroy (rx->panadapter_surface);
  }
  rx->panadapter_surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, mywidth, myheight);
  cairo_t *cr = cairo_create(rx->panadapter_surface);
  cairo_set_source_rgba(cr, COLOUR_PAN_BACKGND);
  cairo_paint(cr);
  cairo_destroy(cr);
  return TRUE;
}

/* Redraw the screen from the surface. Note that the ::draw
 * signal receives a ready-to-be-used cairo_t that is already
 * clipped to only draw the exposed areas of the widget
 */
static gboolean
panadapter_draw_cb (GtkWidget *widget,
                    cairo_t   *cr,
                    gpointer   data) {
  RECEIVER *rx = (RECEIVER *)data;
  if (rx->panadapter_surface) {
    cairo_set_source_surface (cr, rx->panadapter_surface, 0.0, 0.0);
    cairo_paint (cr);
  }
  return FALSE;
}

static gboolean panadapter_button_press_event_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  const RECEIVER *rx = (RECEIVER *)data;
  /*
   * DX cluster spot click?
   * Spots are drawn between y≈20 and y≈38.
   */
  if (event->button == GDK_BUTTON_PRIMARY && (int)event->y <= 40) {
    DX_SPOT hit_spots[DXC_MAX_GROUP];
    int n = 0;
    if (dxcluster_hit_test(rx->id, (int)event->x, (int)event->y, hit_spots, &n)) {
      /* Compute screen coords for the popup */
      GdkWindow *win = gtk_widget_get_window(widget);
      int wx = 0, wy = 0;
      if (win) { gdk_window_get_origin(win, &wx, &wy); }
      int sx = wx + (int)event->x + 12;
      int sy = wy + (int)event->y + 12;
      if (n > 1) { dxcluster_popup_show_group(hit_spots, n, sx, sy); }
      else { dxcluster_popup_show_single(&hit_spots[0], sx, sy); }
      return TRUE;
    }
  }
  return rx_button_press_event(widget, event, data, 0);
}

static gboolean panadapter_button_release_event_cb(GtkWidget *widget, GdkEventButton *event, gpointer data) {
  return rx_button_release_event(widget, event, data, 0);
}

static gboolean panadapter_motion_notify_event_cb(GtkWidget *widget, GdkEventMotion *event, gpointer data) {
  return rx_motion_notify_event(widget, event, data, 0);
}

// cppcheck-suppress constParameterCallback
static gboolean panadapter_scroll_event_cb(GtkWidget *widget, GdkEventScroll *event, gpointer data) {
  return rx_scroll_event(widget, event, data, 0);
}

void rx_panadapter_update(RECEIVER *rx) {
  if (!rx || !rx->panadapter_surface) { return; }
  float *samples;
  cairo_text_extents_t extents;
  long long f;
  long long divisor;
  double soffset;
  int active = (active_receiver == rx);
  int mywidth = gtk_widget_get_allocated_width (rx->panadapter);
  int myheight = gtk_widget_get_allocated_height (rx->panadapter);
  double scalfac = sqrt(mywidth * 0.00125);
  samples = rx->pixel_samples;
  cairo_t *cr;
  cr = cairo_create (rx->panadapter_surface);
  cairo_set_source_rgba(cr, COLOUR_PAN_BACKGND);
  cairo_rectangle(cr, 0, 0, mywidth, myheight);
  cairo_fill(cr);
  int mode = vfo[rx->id].mode;
  long long frequency = vfo[rx->id].frequency;
  int vfoband = vfo[rx->id].band;
  double xoffset, filter_left, filter_right;
  //
  // shadow: this panel is RX1 in diversity mode
  //
  int shadow = (diversity_enabled && rx->id == 1);
  //
  // soffset contains all corrections for attenuation and preamps
  // Perhaps some adjustment is necessary for those old radios which have
  // switchable preamps.
  //
  const BAND *band = band_get_band(vfoband);
  int calib = rx_gain_calibration - band->gaincalib;
  soffset = (double) calib + (double)adc[rx->adc].attenuation - adc[rx->adc].gain;
  if (filter_board == ALEX && rx->adc == 0) {
    soffset += (double)(10 * adc[0].alex_attenuation);
  }
  if (filter_board == CHARLY25 && rx->adc == 0) {
    soffset += (double)(12 * adc[0].alex_attenuation - 18 * (adc[0].preamp + adc[0].dither));
  }
  if (have_preamp && filter_board != CHARLY25) {
    soffset -= (double)(20 * adc[rx->adc].preamp);
  }
  // In diversity mode, the RX2 frequency tracks the RX1 frequency
  if (diversity_enabled && rx->id == 1) {
    frequency = vfo[0].frequency;
    vfoband = vfo[0].band;
    mode = vfo[0].mode;
  }
  filter_left = 0.0;
  filter_right = 0.0;
  xoffset = rx->cAp * vfo[rx->id].offset;
  double rxpos = rx->cBp + xoffset;
  if (!shadow) {
    filter_left  = rx->cAp * rx->filter_low  + rxpos;
    filter_right = rx->cAp * rx->filter_high + rxpos;
    if (mode == modeCWU) {
      filter_left  -= cw_keyer_sidetone_frequency * rx->cAp;
      filter_right -= cw_keyer_sidetone_frequency * rx->cAp;
    } else if (mode == modeCWL) {
      filter_left  += cw_keyer_sidetone_frequency * rx->cAp;
      filter_right += cw_keyer_sidetone_frequency * rx->cAp;
    }
    if (vfoband == band60) {
      for (int i = 0; i < channel_entries; i++) {
        long long low_freq = band_channels_60m[i].frequency - (band_channels_60m[i].width / (long long)2);
        long long hi_freq = band_channels_60m[i].frequency + (band_channels_60m[i].width / (long long)2);
        double x1 = rx->cBp + (low_freq - frequency) * rx->cAp;
        double x2 = rx->cBp + (hi_freq - frequency) * rx->cAp;
        if (x1 < 0.0) { x1 = 0.0; }
        if (x2 > rx->width) { x2 = rx->width; }
        if (x2 - x1 > 1.0) {
          cairo_set_source_rgba(cr, COLOUR_PAN_60M);
          cairo_rectangle(cr, x1, 0.0, x2 - x1, myheight);
          cairo_fill(cr);
        }
      }
    }
    //
    // Filter edges.
    //
    cairo_set_source_rgba (cr, COLOUR_PAN_FILTER);
    cairo_rectangle(cr, filter_left, 0.0, filter_right - filter_left, myheight);
    cairo_fill(cr);
  }
  // plot the levels
  if (active) {
    cairo_set_source_rgba(cr, COLOUR_PAN_LINE);
  } else {
    cairo_set_source_rgba(cr, COLOUR_PAN_LINE_WEAK);
  }
  int panhi = rx->panadapter_high;
  int panlo = rx->panadapter_low;
  double dbm_per_line = (double)myheight / ((double)(panhi - panlo));
  cairo_set_line_width(cr, PAN_LINE_THIN);
  cairo_select_font_face(cr, DISPLAY_FONT_FACE, CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size(cr, 12.0 * scalfac);
  char v[32];
  for (int i = panhi; i >= panlo; i--) {
    int mod = abs(i) % rx->panadapter_step;
    if (mod == 0) {
      double y = (double)(panhi - i) * dbm_per_line;
      cairo_move_to(cr, 0.0, y);
      cairo_line_to(cr, mywidth, y);
      snprintf(v, sizeof(v), "%d dBm", i);
      cairo_move_to(cr, 1, y);
      cairo_show_text(cr, v);
    }
  }
  cairo_set_line_width(cr, PAN_LINE_THIN);
  cairo_stroke(cr);
  //
  // plot frequency markers
  // calculate a divisor such that we have about 65
  // pixels distance between frequency markers,
  // and then round upwards to the  next 1/2/5 seris
  //
  divisor = 65 * scalfac * rx->cB;
  if (divisor > 500000LL) { divisor = 1000000LL; }
  else if (divisor > 200000LL) { divisor = 500000LL; }
  else if (divisor > 100000LL) { divisor = 200000LL; }
  else if (divisor >  50000LL) { divisor = 100000LL; }
  else if (divisor >  20000LL) { divisor =  50000LL; }
  else if (divisor >  10000LL) { divisor =  20000LL; }
  else if (divisor >   5000LL) { divisor =  10000LL; }
  else if (divisor >   2000LL) { divisor =   5000LL; }
  else if (divisor >   1000LL) { divisor =   2000LL; }
  else { divisor =   1000LL; }
  //
  // Calculate the actual distance of frequency markers
  // (in pixels)
  //
  int marker_distance = (rx->pixels * divisor) / rx->sample_rate;
  f = (((frequency + (int)(rx->cA + 0.5)) / divisor) * divisor);
  cairo_select_font_face(cr, DISPLAY_FONT_FACE, CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
  //
  // If space is available, increase font size of freq. labels a bit
  //
  int marker_extra = (marker_distance > 100) ? 2 : 0;
  cairo_set_font_size(cr, (12 + marker_extra) * scalfac);
  for (;;) {
    f += divisor;
    double x = rx->cBp + (double)(f - frequency) * rx->cAp;
    if (x > rx->width) { break; }
    cairo_move_to(cr, x, 0);
    cairo_line_to(cr, x, myheight);
    //
    // For frequency marker lines very close to the left or right
    // edge, do not print a frequency since this probably won't fit
    // on the screen
    //
    if ((x >= 32) && (x <= rx->width - 32)) {
      //
      // For frequencies larger than 10 GHz, we cannot
      // display all digits here so we give three dots
      // and three "MHz" digits
      //
      if (f > 10000000000LL && marker_distance < 80) {
        snprintf(v, sizeof(v), "...%03lld.%03lld", (f / 1000000) % 1000, (f % 1000000) / 1000);
      } else {
        snprintf(v, sizeof(v), "%0lld.%03lld", f / 1000000, (f % 1000000) / 1000);
      }
      // center text at "x" position
      cairo_text_extents(cr, v, &extents);
      cairo_move_to(cr, x - (extents.width / 2.0), (10 + marker_extra) * scalfac);
      cairo_show_text(cr, v);
    }
  }
  cairo_set_line_width(cr, PAN_LINE_THIN);
  cairo_stroke(cr);
  if (vfoband != band60) {
    // band edges
    if (band->frequencyMin != 0LL) {
      double x;
      cairo_set_source_rgba(cr, COLOUR_ALARM);
      cairo_set_line_width(cr, PAN_LINE_THICK);
      x = rx->cBp + (band->frequencyMin - frequency) * rx->cAp;
      if (x >= 0 && x <= rx->width) {
        cairo_move_to(cr, x, 0);
        cairo_line_to(cr, x, myheight);
        cairo_set_line_width(cr, PAN_LINE_EXTRA);
        cairo_stroke(cr);
      }
      x = rx->cBp + (band->frequencyMax - frequency) * rx->cAp;
      if (x >= 0 && x <= rx->width) {
        cairo_move_to(cr, x, 0);
        cairo_line_to(cr, x, myheight);
        cairo_set_line_width(cr, PAN_LINE_EXTRA);
        cairo_stroke(cr);
      }
    }
  }

  //
  // Diversity analysis window.
  //
  // Where the automatic phasing is measuring. Worth showing for the same
  // reason a notch is: it is an invisible setting that changes what the
  // radio does, and it can legitimately sit outside the passband, where
  // there is otherwise nothing at all to see.
  //
  // The frequency reference is the one the filter edges use, not the one
  // the notches use - notch centres are stored relative to the dial,
  // while div_auto_centre is in the shifted frame like filter_low and
  // filter_high. In follow-filter mode the band therefore lands exactly
  // on the filter shading, which is a free check that this is right.
  //
  if (diversity_enabled && div_auto_mode != DIV_MANUAL && rx->id == 0) {
    double wlo = 0.0, whi = 0.0;
    int show = 1;
    //
    // A hand-placed window is measured from the zero-beat note, which is
    // the shifted frame's zero everywhere but CW. div_window_zero() is
    // the same one div_bin_range() places the window with, so what is
    // drawn is what is measured.
    //
    const double wzero = div_window_zero(mode, cw_keyer_sidetone_frequency);
    const double wman_lo = wzero + div_auto_centre - 0.5 * div_auto_width;
    const double wman_hi = wzero + div_auto_centre + 0.5 * div_auto_width;

    switch (div_auto_ref) {
    case DIV_REF_BAND:
      if (div_auto_follow_filter) {
        wlo = rx->filter_low;
        whi = rx->filter_high;
      } else {
        wlo = wman_lo;
        whi = wman_hi;
      }

      break;

    case DIV_REF_CARRIER:
      //
      // The search region, not the few bins finally accumulated: it is
      // the region the operator sets, and seeing it is how they aim at a
      // carrier other than the primary. The default width mid-passband, when
      // Follow RX Filter is ticked.
      //
      if (div_auto_follow_filter) {
        div_carrier_follow_window(rx->filter_low, rx->filter_high, &wlo, &whi);
      } else {
        wlo = wman_lo;
        whi = wman_hi;
      }
      break;

    case DIV_REF_DIGITAL_IQ:
    case DIV_REF_CW:
      //
      // Again the search region. What was found occupied inside it is
      // drawn over the top further down, so both are visible at once:
      // the region is the operator's setting and the span is the
      // measurement, and seeing them disagree is how a region placed on
      // the wrong thing shows itself.
      //
      if (div_auto_follow_filter) {
        wlo = rx->filter_low;
        whi = rx->filter_high;
      } else {
        wlo = wman_lo;
        whi = wman_hi;
      }

      break;

    case DIV_REF_RADE_V1:
      //
      // The whole modem band, on the side the operator's sideband puts
      // it, and deliberately not clipped to the filter: the pilot
      // correlator taps the raw stream ahead of WDSP and needs all thirty
      // carriers whatever the filter is set to. Drawn to the occupied
      // edges, half a carrier spacing beyond the outer carrier centres.
      //
      if (div_rade_side_get() < 0) {
        wlo = -RADE_CORR_OCC_HI;
        whi = -RADE_CORR_OCC_LO;
      } else {
        wlo = RADE_CORR_OCC_LO;
        whi = RADE_CORR_OCC_HI;
      }

      break;

    default:
      show = 0;
      break;
    }

    if (show && whi > wlo) {
      double l = rx->cAp * wlo + xoffset + rx->cBp;
      double r = rx->cAp * whi + xoffset + rx->cBp;

      if (mode == modeCWU) {
        l -= cw_keyer_sidetone_frequency * rx->cAp;
        r -= cw_keyer_sidetone_frequency * rx->cAp;
      } else if (mode == modeCWL) {
        l += cw_keyer_sidetone_frequency * rx->cAp;
        r += cw_keyer_sidetone_frequency * rx->cAp;
      }

      //
      // The theme's "ok" accent at a low alpha of our own. Reusing an
      // existing colour keeps this out of theme.c entirely; the alpha is
      // set here because "ok" is opaque, being meant for text and lines.
      //
      const THEME *t = theme_get_active();
      cairo_set_source_rgba(cr, t->ok[0], t->ok[1], t->ok[2], 0.20);
      cairo_rectangle(cr, l, 0.0, r - l, myheight);
      cairo_fill(cr);

      //
      // In digital mode, shade the bins found occupied inside the region;
      // in CW, the tone being tracked. Same accent again but stronger, so
      // it reads as "this part of the region is what is being measured"
      // rather than as a second thing.
      //
      if ((div_auto_ref == DIV_REF_DIGITAL_IQ || div_auto_ref == DIV_REF_CW) && div_auto_occ_valid) {
        double ol = rx->cAp * div_auto_occ_lo + xoffset + rx->cBp;
        double oh = rx->cAp * div_auto_occ_hi + xoffset + rx->cBp;

        if (mode == modeCWU) {
          ol -= cw_keyer_sidetone_frequency * rx->cAp;
          oh -= cw_keyer_sidetone_frequency * rx->cAp;
        } else if (mode == modeCWL) {
          ol += cw_keyer_sidetone_frequency * rx->cAp;
          oh += cw_keyer_sidetone_frequency * rx->cAp;
        }

        //
        // Clipped to the region: the span is computed from bin indices
        // and rounded outwards by half a bin, so it can overhang the
        // region it came from by a fraction of a bin.
        //
        if (ol < l) { ol = l; }

        if (oh > r) { oh = r; }

        if (oh > ol) {
          cairo_set_source_rgba(cr, t->ok[0], t->ok[1], t->ok[2], 0.35);
          cairo_rectangle(cr, ol, 0.0, oh - ol, myheight);
          cairo_fill(cr);
        }
      }

      //
      // In carrier mode, mark where the tracker has actually settled
      // inside that region.
      //
      if (div_auto_ref == DIV_REF_CARRIER && div_auto_carrier_valid) {
        double c = rx->cAp * div_auto_carrier + xoffset + rx->cBp;

        if (mode == modeCWU) { c -= cw_keyer_sidetone_frequency * rx->cAp; }

        if (mode == modeCWL) { c += cw_keyer_sidetone_frequency * rx->cAp; }

        cairo_set_source_rgba(cr, t->ok[0], t->ok[1], t->ok[2], 0.80);
        cairo_set_line_width(cr, PAN_LINE_THIN);
        cairo_move_to(cr, c, 0.0);
        cairo_line_to(cr, c, myheight);
        cairo_stroke(cr);
      }
    }
  }

  //
  // (Multi-) Notches
  //
  for (int i = 0; i < 3; i++) {
    if (rx->multi_notch_enable[i]) {
      double l = rx->cAp * (rx->multi_notch_center[i] - 0.5 * rx->multi_notch_width[i]) + rx->cBp;
      double w = rx->cAp *  rx->multi_notch_width[i];
      cairo_set_source_rgba (cr, COLOUR_PAN_NOTCH);
      cairo_rectangle(cr, l, 0.0, w, myheight);
      cairo_fill(cr);
#if 0
      if (w < 10.0) {
        //
        // If the width of the notch area is less than 10 pixels,
        // draw a vertical yellow line to help guiding the eye
        //
        const double dash[] = { 12.0, 24.0 };
        double c = rx->cAp * rx->multi_notch_center[i] + rx->cBp;
        cairo_set_source_rgba (cr, COLOUR_PAN_NOTCHLINE);
        cairo_set_line_width(cr, PAN_LINE_THICK);
        cairo_set_dash(cr, dash, 2, 0.0);
        cairo_move_to(cr, c, 0.0);
        cairo_line_to(cr, c, myheight);
        cairo_stroke(cr);
        cairo_set_dash(cr, dash, 0, 0.0);
      }
#endif
    }
  }
  if (remoteclient.running && rx->id == 0) {
    char text[64];
    cairo_select_font_face(cr, DISPLAY_FONT_FACE, CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_source_rgba(cr, COLOUR_SHADE);
    cairo_set_font_size(cr, 20.0 * scalfac);
    inet_ntop(AF_INET, &(((struct sockaddr_in *)&remoteclient.address)->sin_addr), text, 64);
    cairo_text_extents(cr, text, &extents);
    cairo_move_to(cr, ((double)mywidth / 2.0) - (extents.width / 2.0), (double)myheight / 2.0);
    cairo_show_text(cr, text);
  }
  // agc
  if (rx->agc != AGC_OFF && rx->agc != AGC_FIXED) {
    cairo_set_line_width(cr, PAN_LINE_THICK);
    double knee_y = rx->agc_thresh + soffset;
    knee_y = floor((panhi - knee_y)
                   * (double) myheight
                   / (double) (panhi - panlo));
    double hang_y = rx->agc_hang + soffset;
    hang_y = floor((panhi - hang_y)
                   * (double) myheight
                   / (double) (panhi - panlo));
    if (rx->agc != AGC_MEDIUM && rx->agc != AGC_FAST) {
      if (active) {
        cairo_set_source_rgba(cr, COLOUR_ATTN);
      } else {
        cairo_set_source_rgba(cr, COLOUR_ATTN_WEAK);
      }
      cairo_move_to(cr, 40.0, hang_y - 8.0);
      cairo_rectangle(cr, 40, hang_y - 8.0, 8.0, 8.0);
      cairo_fill(cr);
      cairo_move_to(cr, 40.0, hang_y);
      cairo_line_to(cr, (double)mywidth - 40.0, hang_y);
      cairo_set_line_width(cr, PAN_LINE_THICK);
      cairo_stroke(cr);
      cairo_move_to(cr, 48.0, hang_y);
      cairo_show_text(cr, "-H");
    }
    if (active) {
      cairo_set_source_rgba(cr, COLOUR_OK);
    } else {
      cairo_set_source_rgba(cr, COLOUR_OK_WEAK);
    }
    cairo_move_to(cr, 40.0, knee_y - 8.0);
    cairo_rectangle(cr, 40, knee_y - 8.0, 8.0, 8.0);
    cairo_fill(cr);
    cairo_move_to(cr, 40.0, knee_y);
    cairo_line_to(cr, (double)mywidth - 40.0, knee_y);
    cairo_set_line_width(cr, PAN_LINE_THICK);
    cairo_stroke(cr);
    cairo_move_to(cr, 48.0, knee_y);
    cairo_show_text(cr, "-G");
  }
  // cursor
  if (active) {
    cairo_set_source_rgba(cr, COLOUR_ALARM);
  } else {
    cairo_set_source_rgba(cr, COLOUR_ALARM_WEAK);
  }
  cairo_move_to(cr, rxpos, 0.0);
  cairo_line_to(cr, rxpos, myheight);
  cairo_set_line_width(cr, PAN_LINE_THICK);
  cairo_stroke(cr);
  if (rx->pixels_available) {
    //
    // draw spectrum
    //
    double s1;
    samples[0] = -200.0;
    samples[mywidth - 1] = -200.0;
    //
    // most HPSDR only have attenuation (no gain), while HermesLite-II and SOAPY use gain (no attenuation)
    //
    s1 = (double)samples[0] + soffset;
    s1 = floor((panhi - s1)
               * (double) myheight
               / (double) (panhi - panlo));
    cairo_move_to(cr, 0.0, s1);
    //
    // Determine noise floor and strongest peak in the passband "on the fly"
    //
    int noisecount = 0;
    if (!shadow) {
      int ifl = (int) (filter_left + 0.5);
      int ifr = (int) (filter_right + 0.5);
      if (ifl < 0) { ifl = 0; }
      if (ifr >= mywidth) { ifr = mywidth - 1; }
      int maxi = ifl;
      double smax = samples[ifl];
      for (int i = ifl + 1; i <= ifr; i++) {
        double s2 = (double)samples[i] + soffset;
        if (s2 > smax) {
          maxi = i;
          smax = s2;
        }
      }
      long long fmax = frequency + (maxi - rxpos) / rx->cAp;
      //
      // If smax is larger than ZBlevel, this marks a new frequency
      // else, lower the old max with 5 dB per second
      //
      if (smax > rx->ZBlevel) {
        rx->ZBfreq = fmax;
        rx->ZBlevel = smax;
      } else {
        rx->ZBlevel = rx->ZBlevel - 5.0 / rx->fps;
      }
    }
    for (int i = 1; i < mywidth; i++) {
      double s2 = (double)samples[i] + soffset;
      //
      // Count number of pixels that exceed the noise floor
      // The target for this value is one fourth of all pixels
      //
      if (s2 > rx->noise_floor && !shadow) { noisecount++; }
      s2 = floor((panhi - s2)
                 * (double) myheight
                 / (double) (panhi - panlo));
      cairo_line_to(cr, i, s2);
    }
    if (!shadow) {
      double noisefrac = (double) noisecount / (double) mywidth;
      double min5 = 50.0 / rx->fps;
      double min1 = 10.0 / rx->fps;
      if (noisefrac > 0.8) {
        // nearly all pixels above the noise floor: it is much too low
        rx->noise_floor += min5;
      } else if (noisefrac > 0.3) {
        // too many pixels above the noise floor: it is too low
        rx->noise_floor += min1;
      } else if (noisefrac > 0.1) {
        // This is the target area
      } else if (noisefrac > 0.02) {
        //too few pixels above the noise floor: it is too high
        rx->noise_floor -= min1;
      } else {
        //almost no pixels above the noise floor: it is much too high
        rx->noise_floor -= min5;
      }
      if (rx->agc_automatic_gain && !radio_is_remote) {
        //
        // Bind "AGC green line" to the just determined noise floor,
        // but do not change AGC gain if there are slight oscillations
        //
        if (rx->agc_thresh + soffset > rx->noise_floor + 10.0) {
          // green line well above noise floor: increase AGC gain strongly
          rx->agc_gain += min5;
          rx_set_agc(rx);
        }
        if (rx->agc_thresh + soffset > rx->noise_floor + 3.0) {
          // green line above noise floor: increase AGC gain
          rx->agc_gain += min1;
          rx_set_agc(rx);
        } else if (rx->agc_thresh + soffset > rx->noise_floor - 3.0) {
          // do nothing. This is the target area
        } else if (rx->agc_thresh + soffset > rx->noise_floor - 10.0) {
          // green line below noise floor: decrease AGC gain
          rx->agc_gain -= min1;
          rx_set_agc(rx);
        } else {
          // green line well below noise floor: decrease AGC gain strongly
          rx->agc_gain -= min5;
          rx_set_agc(rx);
        }
      }
      if (rx->pan_low_automatic) {
        //
        // Note this works independently on the client
        //
        // We do not want to make the panadapter "nervous".
        // The panlow value is rounded to a multiple of 5, and
        // an adjustment is only made if the difference between
        // the target and the nominal value is larger than 5.
        // For example, a noise floor oscillating between -119 and -121
        // will constantly have pan_low = -120. Likewise, a noise floor
        // oscillating between -116 and -118 will either have a constant
        // (non-oscillating) pan_low of -115 or -120.
        //
        int target = rx->noise_floor - 25;
        target = 5 * (target / 5);
        if (rx->panadapter_low > target + 5 || rx->panadapter_low < target - 5) {
          rx->panadapter_low = target;
        }
      }
    }
    cairo_pattern_t *gradient;
    gradient = NULL;
    if (rx->display_gradient) {
      gradient = cairo_pattern_create_linear(0.0, myheight, 0.0, 0.0);
      // calculate where S9 is
      double S9 = -73;
      if (vfo[rx->id].frequency > 30000000LL) {
        S9 = -93;
      }
      S9 = floor((panhi - S9)
                 * (double) myheight
                 / (double) (panhi - panlo));
      S9 = 1.0 - (S9 / (double)myheight);
      if (active) {
        cairo_pattern_add_color_stop_rgba(gradient, 0.0,         COLOUR_GRAD1);
        cairo_pattern_add_color_stop_rgba(gradient, S9 / 3.0,      COLOUR_GRAD2);
        cairo_pattern_add_color_stop_rgba(gradient, (S9 / 3.0) * 2.0, COLOUR_GRAD3);
        cairo_pattern_add_color_stop_rgba(gradient, S9,          COLOUR_GRAD4);
      } else {
        cairo_pattern_add_color_stop_rgba(gradient, 0.0,         COLOUR_GRAD1_WEAK);
        cairo_pattern_add_color_stop_rgba(gradient, S9 / 3.0,      COLOUR_GRAD2_WEAK);
        cairo_pattern_add_color_stop_rgba(gradient, (S9 / 3.0) * 2.0, COLOUR_GRAD3_WEAK);
        cairo_pattern_add_color_stop_rgba(gradient, S9,          COLOUR_GRAD4_WEAK);
      }
      cairo_set_source(cr, gradient);
    } else {
      //
      // Different shades of gray
      //
      if (active) {
        if (!rx->display_filled) {
          cairo_set_source_rgba(cr, COLOUR_PAN_LINE1);
        } else {
          cairo_set_source_rgba(cr, COLOUR_PAN_FILL1);
        }
      } else {
        if (!rx->display_filled) {
          cairo_set_source_rgba(cr, COLOUR_PAN_LINE2);
        } else {
          cairo_set_source_rgba(cr, COLOUR_PAN_FILL2);
        }
      }
    }
    if (rx->display_filled) {
      cairo_close_path (cr);
      cairo_fill_preserve (cr);
      cairo_set_line_width(cr, PAN_LINE_THIN);
    } else {
      //
      // if not filling, use thicker line
      //
      cairo_set_line_width(cr, PAN_LINE_THICK);
    }
    cairo_stroke(cr);
    if (gradient) {
      cairo_pattern_destroy(gradient);
    }
    if (rx->panadapter_peaks_on != 0 && !shadow) {
      int num_peaks = rx->panadapter_num_peaks;
      gboolean peaks_in_passband = SET(rx->panadapter_peaks_in_passband_filled);
      gboolean hide_noise = SET(rx->panadapter_hide_noise_filled);
      int ignore_range_divider = rx->panadapter_ignore_range_divider;
      int ignore_range = (mywidth + ignore_range_divider - 1) / ignore_range_divider; // Round up
      double peaks[num_peaks];
      int peak_positions[num_peaks];
      for (int a = 0; a < num_peaks; a++) {
        peaks[a] = -200;
        peak_positions[a] = 0;
      }
      // Detect peaks
      double filter_left_bound = peaks_in_passband ? filter_left : 0;
      double filter_right_bound = peaks_in_passband ? filter_right : mywidth;
      for (int i = 1; i < mywidth - 1; i++) {
        if (i >= filter_left_bound && i <= filter_right_bound) {
          double s = (double)samples[i] + soffset;
          // Check if the point is a peak
          if ((!hide_noise || s >= rx->noise_floor + 5.0) && s > samples[i - 1] && s > samples[i + 1]) {
            int replace_index = -1;
            int start_range = i - ignore_range;
            int end_range = i + ignore_range;
            // Check if the peak is within the ignore range of any existing peak
            for (int j = 0; j < num_peaks; j++) {
              if (peak_positions[j] >= start_range && peak_positions[j] <= end_range) {
                if (s > peaks[j]) {
                  replace_index = j;
                  break;
                } else {
                  replace_index = -2;
                  break;
                }
              }
            }
            // Replace the existing peak if a higher peak is found within the ignore range
            if (replace_index >= 0) {
              peaks[replace_index] = s;
              peak_positions[replace_index] = i;
            }
            // Add the peak if no peaks are found within the ignore range
            else if (replace_index == -1) {
              // Find the index of the lowest peak
              int lowest_peak_index = 0;
              for (int j = 1; j < num_peaks; j++) {
                if (peaks[j] < peaks[lowest_peak_index]) {
                  lowest_peak_index = j;
                }
              }
              // Replace the lowest peak if the current peak is higher
              if (s > peaks[lowest_peak_index]) {
                peaks[lowest_peak_index] = s;
                peak_positions[lowest_peak_index] = i;
              }
            }
          }
        }
      }
      // Sort peaks in descending order
      for (int i = 0; i < num_peaks - 1; i++) {
        for (int j = i + 1; j < num_peaks; j++) {
          if (peaks[i] < peaks[j]) {
            double temp_peak = peaks[i];
            peaks[i] = peaks[j];
            peaks[j] = temp_peak;
            int temp_pos = peak_positions[i];
            peak_positions[i] = peak_positions[j];
            peak_positions[j] = temp_pos;
          }
        }
      }
      // Draw peak values on the chart
      cairo_set_source_rgba(cr, COLOUR_PAN_TEXT); // Set text color
      cairo_select_font_face(cr, DISPLAY_FONT_FACE, CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
      cairo_set_font_size(cr, 12.0 * scalfac);
      double previous_text_positions[num_peaks][2]; // Store previous text positions (x, y)
      for (int j = 0; j < num_peaks; j++) {
        previous_text_positions[j][0] = -1; // Initialise x positions
        previous_text_positions[j][1] = -1; // Initialise y positions
      }
      for (int j = 0; j < num_peaks; j++) {
        if (peak_positions[j] > 0) {
          char peak_label[32];
          snprintf(peak_label, sizeof(peak_label), "%.1f", peaks[j]);
          cairo_text_extents(cr, peak_label, &extents);
          // Calculate initial text position: slightly above the peak
          double text_x = peak_positions[j];
          double text_y = floor((panhi - peaks[j])
                                * (double)myheight
                                / (double) (panhi - panlo)) - 5;
          // Ensure text stays within the drawing area
          if (text_y < extents.height) {
            text_y = extents.height; // Push text down to fit inside the top boundary
          }
          // Adjust position to avoid overlap with previous labels
          for (int k = 0; k < j; k++) {
            double prev_x = previous_text_positions[k][0];
            double prev_y = previous_text_positions[k][1];
            if (prev_x >= 0 && prev_y >= 0) {
              double distance_x = fabs(text_x - prev_x);
              double distance_y = fabs(text_y - prev_y);
              if (distance_y < extents.height && distance_x < extents.width) {
                // Try moving vertically first
                if (text_y + extents.height < myheight) {
                  text_y += extents.height + 5; // Move below
                } else if (text_y - extents.height > 0) {
                  text_y -= extents.height + 5; // Move above
                } else {
                  // Move horizontally if no vertical space is available
                  if (text_x + extents.width < mywidth) {
                    text_x += extents.width + 5; // Move right
                  } else if (text_x - extents.width > 0) {
                    text_x -= extents.width + 5; // Move left
                  }
                }
              }
            }
          }
          // Draw text
          cairo_move_to(cr, text_x - (extents.width / 2.0), text_y);
          cairo_show_text(cr, peak_label);
          // Store current text position for overlap checks
          previous_text_positions[j][0] = text_x;
          previous_text_positions[j][1] = text_y;
        }
      }
    }
  }
  if (rx->id == 0) {
    display_panadapter_messages(cr, mywidth, rx->fps);
  }
  //
  // For horizontal stacking, draw a vertical separator,
  // at the right edge of RX1, and at the left
  // edge of RX2.
  //
  if (rx_stack_horizontal && receivers > 1) {
    if (rx->id == 0) {
      cairo_move_to(cr, mywidth - 1, 0);
      cairo_line_to(cr, mywidth - 1, myheight);
    } else {
      cairo_move_to(cr, 0, 0);
      cairo_line_to(cr, 0, myheight);
    }
    cairo_set_source_rgba(cr, COLOUR_PAN_LINE);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
  }
  //
  // DX cluster spots overlay
  // drawn last so it sits on top of trace + grid
  //
  dxcluster_draw_spots(cr, rx->id, frequency, rx->cAp, rx->cBp, mywidth, myheight);
  cairo_destroy (cr);
  gtk_widget_queue_draw (rx->panadapter);
}

void rx_panadapter_init(RECEIVER *rx, int width, int height) {
  rx->panadapter_surface = NULL;
  rx->panadapter = gtk_drawing_area_new ();
  gtk_widget_set_size_request (rx->panadapter, width, height);
  /* Signals used to handle the backing surface */
  g_signal_connect (rx->panadapter, "draw", G_CALLBACK (panadapter_draw_cb), rx);
  g_signal_connect (rx->panadapter, "configure-event", G_CALLBACK (panadapter_configure_event_cb), rx);
  /* Event signals */
  g_signal_connect (rx->panadapter, "motion-notify-event", G_CALLBACK (panadapter_motion_notify_event_cb), rx);
  g_signal_connect (rx->panadapter, "button-press-event", G_CALLBACK (panadapter_button_press_event_cb), rx);
  g_signal_connect (rx->panadapter, "button-release-event", G_CALLBACK (panadapter_button_release_event_cb), rx);
  //
  // Note the scroll event is generated from  to both RX1/RX2 AND the vfo panel and will scroll the active receiver only
  //
  g_signal_connect(rx->panadapter, "scroll_event", G_CALLBACK(panadapter_scroll_event_cb), NULL);
  /* Ask to receive events the drawing area doesn't normally
   * subscribe to. In particular, we need to ask for the
   * button press and motion notify events that want to handle.
   */
  gtk_widget_set_events (rx->panadapter, gtk_widget_get_events (rx->panadapter)
                         | GDK_BUTTON_PRESS_MASK
                         | GDK_BUTTON_RELEASE_MASK
                         | GDK_BUTTON1_MOTION_MASK
                         | GDK_SCROLL_MASK
                         | GDK_POINTER_MOTION_MASK
                         | GDK_POINTER_MOTION_HINT_MASK);
}

void display_panadapter_messages(cairo_t *cr, int width, unsigned int fps) {
  char text[64];
  double scalfac = sqrt(width * 0.00125);
  if (display_warnings || remoteclient.running) {
    //
    // Sequence errors
    // ADC overloads
    // TX FIFO under- and overruns
    // high SWR warning
    //
    // Are shown on display for 2 seconds
    //
    // If we are the server and there is a client, we must
    // do the display otherwise the indicators will not be
    // cleared after two seconds (remoteclient.running
    // will be FALSE if we are the client)
    //
    cairo_set_source_rgba(cr, COLOUR_ALARM);
    cairo_set_font_size(cr, 12.0 * scalfac);
    if (sequence_errors != 0) {
      static unsigned int sequence_error_count = 0;
      cairo_move_to(cr, 100.0 * scalfac, 50.0 * scalfac);
      cairo_show_text(cr, "Sequence Error");
      sequence_error_count++;
      if (sequence_error_count == 2 * fps) {
        sequence_errors = 0;
        sequence_error_count = 0;
      }
    }
    if (adc[0].overload || adc[1].overload) {
      static unsigned int adc_error_count = 0;
      cairo_move_to(cr, 100.0 * scalfac, 70.0 * scalfac);
      if (adc[0].overload && !adc[1].overload) {
        cairo_show_text(cr, "ADC0 overload");
      }
      if (adc[1].overload && !adc[0].overload) {
        cairo_show_text(cr, "ADC1 overload");
      }
      if (adc[0].overload && adc[1].overload) {
        cairo_show_text(cr, "ADC0+1 overload");
      }
      adc_error_count++;
      if (adc_error_count > 2 * fps) {
        adc_error_count = 0;
        adc[0].overload = 0;
        adc[1].overload = 0;
#ifdef USBOZY
        mercury_overload[0] = 0;
        mercury_overload[1] = 0;
#endif
      }
    }
    if (high_swr_seen) {
      static unsigned int swr_protection_count = 0;
      cairo_move_to(cr, 100.0 * scalfac, 90.0 * scalfac);
      snprintf(text, sizeof(text), "! High SWR");
      cairo_show_text(cr, text);
      swr_protection_count++;
      if (swr_protection_count >= 3 * fps) {
        high_swr_seen = 0;
        swr_protection_count = 0;
      }
    }
    static unsigned int tx_fifo_count = 0;
    if (tx_fifo_underrun) {
      cairo_move_to(cr, 100.0 * scalfac, 110.0 * scalfac);
      cairo_show_text(cr, "TX Underrun");
      tx_fifo_count++;
    }
    if (tx_fifo_overrun) {
      cairo_move_to(cr, 100.0 * scalfac, 130.0 * scalfac);
      cairo_show_text(cr, "TX Overrun");
      tx_fifo_count++;
    }
    if (tx_fifo_count >= 2 * fps) {
      tx_fifo_underrun = 0;
      tx_fifo_overrun = 0;
      tx_fifo_count = 0;
    }
  }
  if (TxInhibit) {
    cairo_set_source_rgba(cr, COLOUR_ALARM);
    cairo_set_font_size(cr, 16.0 * scalfac);
    cairo_move_to(cr, 100.0 * scalfac, 30.0 * scalfac);
    cairo_show_text(cr, "TX Inhibit");
  }
  if (display_pacurr && isTransmitting && !TxInhibit) {
    double v;  // value
    int flag;  // 0: dont, 1: do
    static unsigned int count = 0;
    //
    // Display a maximum value twice per second
    // to avoid flicker
    //
    static double max1 = 0.0;
    static double max2 = 0.0;
    cairo_set_source_rgba(cr, COLOUR_ATTN);
    cairo_set_font_size(cr, 16.0 * scalfac);
    //
    // Supply voltage or PA temperature
    //
    switch (device) {
    case DEVICE_HERMES_LITE2:
      // (3.26*(ExPwr/4096.0) - 0.5) /0.01
      v = 0.0795898 * exciter_power - 50.0;
      if (v < 0) { v = 0; }
      if (count == 0) { max1 = v; }
      snprintf(text, sizeof(text), "%0.0f°C", max1);
      flag = 1;
      break;
    //
    // The G1 slow ADCs have VADC=3.3Volt, so we use the
    // ANAN-7000 conversion constants except for changing
    // VADC from 5 to 3.3 (the same applies to the current
    // reading below).
    //
    case DEVICE_G2E:
    case NEW_DEVICE_G2E:
      // 3.3 (ADC0_avg / 4095 )* VDiv, VDiv = (22.0 + 1.0) / 1.1
      v = 0.0168498 * ADC0;
      if (v < 0) { v = 0; }
      if (count == 0) { max1 = v; }
      snprintf(text, sizeof(text), "%0.1fV", max1);
      flag = 1;
      break;
    case DEVICE_ORION2:
    case NEW_DEVICE_ORION2:
    case NEW_DEVICE_SATURN:
      // 5 (ADC0_avg / 4095 )* VDiv, VDiv = (22.0 + 1.0) / 1.1
      v = 0.02553 * ADC0;
      if (v < 0) { v = 0; }
      if (count == 0) { max1 = v; }
      snprintf(text, sizeof(text), "%0.1fV", max1);
      flag = 1;
      break;
    default:
      flag = 0;
      break;
    }
    if (flag) {
      cairo_move_to(cr, 100.0 * scalfac, 30.0 * scalfac);
      cairo_show_text(cr, text);
    }
    //
    // PA current
    //
    switch (device) {
    case DEVICE_HERMES_LITE2:
      // 1270 ((3.26f * (ADC0 / 4096)) / 50) / 0.04
      v = 0.505396 * ADC0;
      if (v < 0) { v = 0; }
      if (count == 0) { max2 = v; }
      snprintf(text, sizeof(text), "%0.0fmA", max2);
      flag = 1;
      break;
    case DEVICE_G2E:
    case NEW_DEVICE_G2E:
      // ((ADC1*3300)/4095 - Voff)/Sens, Voff = 360, Sens = 120
      v = 0.00671387 * ADC1 - 3.0;
      if (v < 0) { v = 0; }
      if (count == 0) { max2 = v; }
      snprintf(text, sizeof(text), "%0.1fA", max2);
      flag = 1;
      break;
    case DEVICE_ORION2:
    case NEW_DEVICE_ORION2:
      // ((ADC1*5000)/4095 - Voff)/Sens, Voff = 360, Sens = 120
      v = 0.0101725 * ADC1 - 3.0;
      if (v < 0) { v = 0; }
      if (count == 0) { max2 = v; }
      snprintf(text, sizeof(text), "%0.1fA", max2);
      flag = 1;
      break;
    case NEW_DEVICE_SATURN:
      // ((ADC1*5000)/4095 - Voff)/Sens, Voff = 0, Sens = 66.23
      v = 0.0184358 * ADC1;
      if (v < 0) { v = 0; }
      if (count == 0) { max2 = v; }
      snprintf(text, sizeof(text), "%0.1fA", max2);
      flag = 1;
      break;
    default:
      flag = 0;
      break;
    }
    if (flag) {
      cairo_move_to(cr, 160.0 * scalfac, 30.0 * scalfac);
      cairo_show_text(cr, text);
    }
    if (++count >= fps / 2) { count = 0; }
  }
  if (capture_state == CAP_RECORDING || capture_state == CAP_XMIT
      || capture_state == CAP_REPLAY
      || capture_state == CAP_AVAIL) {
    static unsigned int cap_count = 0;
    double cx = (double) width - 100.0 * scalfac;
    double cy = 30.0 * scalfac;
    cairo_set_source_rgba(cr, COLOUR_ATTN);
    cairo_set_font_size(cr, 16.0 * scalfac);
    cairo_set_line_width(cr, 2.0);
    cairo_move_to(cr, cx, cy +  5.0);
    cairo_line_to(cr, cx + 90.0 * scalfac, cy +  5.0 * scalfac);
    cairo_line_to(cr, cx + 90.0 * scalfac, cy + 20.0 * scalfac);
    cairo_line_to(cr, cx, cy + 20.0 * scalfac);
    cairo_line_to(cr, cx, cy +  5.0 * scalfac);
    if (capture_state == CAP_XMIT || capture_state == CAP_REPLAY) {
      cairo_move_to(cr, cx + (90.0 * scalfac * capture_record_pointer) / capture_max, cy +  5.0 * scalfac);
      cairo_line_to(cr, cx + (90.0 * scalfac * capture_record_pointer) / capture_max, cy + 20.0 * scalfac);
    }
    cairo_stroke(cr);
    cairo_move_to(cr, cx, cy);
    switch (capture_state) {
    case CAP_RECORDING:
      cairo_show_text(cr, "Record");
      cairo_rectangle(cr, cx, cy + 5.0, (90.0 * scalfac * capture_record_pointer) / capture_max, 15.0 * scalfac);
      cairo_fill(cr);
      break;
    case CAP_REPLAY:
    case CAP_XMIT:
      cairo_set_source_rgba(cr, COLOUR_ALARM);
      if (capture_state == CAP_REPLAY) {
        cairo_show_text(cr, "Replay");
      } else {
        cairo_show_text(cr, "Transmit");
      }
      cairo_rectangle(cr, cx + 1.0, cy + 6.0, (90.0 * scalfac * capture_replay_pointer) / capture_max - 1.0, 13.0 * scalfac);
      cairo_fill(cr);
      break;
    case CAP_AVAIL:
      cairo_show_text(cr, "Available");
      cairo_rectangle(cr, cx, cy + 5.0, (90.0 * scalfac * capture_record_pointer) / capture_max, 15.0 * scalfac);
      cairo_fill(cr);
      cap_count++;
      if (cap_count > 30 * fps) {
        capture_state = CAP_GOTOSLEEP;
        schedule_action(CAPTURE, PRESSED, 0);
        cap_count = 0;
      }
      break;
    }
  }
}
