/* Copyright (C)
*  2020 - John Melton, G0ORX/N6LYT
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

/*
 * This file contains stuff exectued only on the client side
 */

#include <gtk/gtk.h>
#include <stdint.h>
#include <netinet/in.h>
#include <fcntl.h>
#include <math.h>
#include <netdb.h>
#include <openssl/sha.h>
#include <opus/opus.h>
#include <zlib.h>
#include <sys/time.h>
#include <errno.h>

#ifdef __APPLE__
#include "MacOS.h"  // emulate clock_gettime on old MacOS systems
#else

// using clock_nanosleep of librt
extern int clock_nanosleep(clockid_t __clock_id, int __flags,
                           __const struct timespec *__req,
                           struct timespec *__rem);
#endif

#include "audio.h"
#include "band.h"
#include "client_server.h"
#include "diversity_auto.h"
#include "ext.h"
#include "filter.h"
#include "main.h"
#include "message.h"
#include "meter.h"
#include "profiles.h"
#include "radio.h"
#include "rx_panadapter.h"
#include "sliders.h"
#include "store.h"
#ifdef TCI
  #include "tci.h"
  #include "tci_audio.h"
#endif
#include "transmitter.h"
#include "tx_panadapter.h"
#include "vfo.h"
#include "waterfall.h"

int cl_sock_tcp = -1;
int remote_auto_reconnect = 0;
int remote_latency_ms = 0;
int remote_started = 0; // This will be set to 1 upon the first CMD_START_RADIO received

static GMutex accumulated_mutex;
static int accumulated_steps[2] = {0, 0};
static long long accumulated_hz[2] = {0LL, 0LL};
static int accumulated_round[2] = {FALSE, FALSE};
guint check_vfo_timer_id = 0;
static int cl_sock_udp = -1;
static struct sockaddr_in server_address;

//
// old_rx1mode and old_txmode store the current RX1 and TX mode
// and this is used to detect mode changes which may then
// induce a change of the local audio setup
//
static int old_rx1mode = -1;
static int old_txmode = -1;

OpusEncoder *tx_opus_enc;
OpusDecoder *opus_dec[2];

static gpointer client_tcp_thread(gpointer arg);

//
// version of connect() which takes a time-out.
// take from monoxid.net
//

static int connect_wait (int sockno, struct sockaddr *addr, size_t addrlen, struct timeval *timeout) {
  int res, opt;
  // get socket flags
  if ((opt = fcntl (sockno, F_GETFL, NULL)) < 0) {
    return -1;
  }
  // set socket non-blocking
  if (fcntl (sockno, F_SETFL, opt | O_NONBLOCK) < 0) {
    return -1;
  }
  // try to connect
  if ((res = connect (sockno, addr, addrlen)) < 0) {
    if (errno == EINPROGRESS) {
      fd_set wait_set;
      // make file descriptor set with socket
      FD_ZERO (&wait_set);
      FD_SET (sockno, &wait_set);
      // wait for socket to be writable; return after given timeout
      res = select (sockno + 1, NULL, &wait_set, NULL, timeout);
    }
  } else {
    // connection was successful immediately
    res = 1;
  }
  // reset socket flags
  if (fcntl (sockno, F_SETFL, opt) < 0) {
    return -1;
  }
  if (res < 0) {
    // an error occured in connect or select
    return -1;
  } else if (res == 0) {
    // time-out
    return -2;
  } else {
    socklen_t len = sizeof (opt);
    // check for errors in socket layer
    if (getsockopt (sockno, SOL_SOCKET, SO_ERROR, &opt, &len) < 0) {
      return -1;
    }
    // there was an error
    if (opt) {
      errno = opt;
      return -1;
    }
  }
  return 0;
}

//
// Return values:
//  0  successfully connected
// -1  general error
// -2  timeout upon connecting
// -3  host name could not be resolved
// -4  wrong version number
// -5  wrong password
//
int radio_connect_remote(char *host, int port, const char *pwd) {
  struct timeval timeout;
  int on = 1;
  int rc, err;
  //
  // store data for reconnect
  //
  client_port = port;
  snprintf(client_host, sizeof(client_host), "%s", host);
  snprintf(client_pwd,  sizeof(client_pwd),  "%s", pwd);
  cl_sock_tcp = socket(AF_INET, SOCK_STREAM, 0);
  static char server_host[128];
  if (cl_sock_tcp == -1) {
    t_print("%s: socket creation failed...\n", __func__);
    return -1;
  }
  setsockopt(cl_sock_tcp, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
  setsockopt(cl_sock_tcp, SOL_SOCKET, SO_REUSEPORT, &on, sizeof(on));
  struct hostent *server = gethostbyname(host);
  if (server == NULL) {
    t_print("%s: no such host: %s\n", __func__, host);
    close(cl_sock_tcp);
    return -3;
  }
  // assign IP, PORT and connect
  memset(&server_address, 0, sizeof(server_address));
  server_address.sin_family = AF_INET;
  bcopy((char *)server->h_addr, (char *)&server_address.sin_addr.s_addr, server->h_length);
  server_address.sin_port = htons(port);
  timeout.tv_sec = 10;
  timeout.tv_usec = 0;
  rc = connect_wait(cl_sock_tcp, (struct sockaddr *)&server_address, sizeof(server_address), &timeout);
  if (rc != 0) {
    t_perror("ConnectWait");
    close(cl_sock_tcp);
    return rc;  // -1: general error, -2: timeout
  }
  t_print("%s: socket %d bound to %s:%d\n", __func__, cl_sock_tcp, host, ntohs(server_address.sin_port));
  unsigned char s[2 * SHA512_DIGEST_LENGTH];
  unsigned char sha[SHA512_DIGEST_LENGTH];
  if (recv_tcp(cl_sock_tcp, (char *)s, 4) < 0) {
    t_print("%s: Could not receive Version number\n", __func__);
    close(cl_sock_tcp);
    return -1;
  }
  if (((CLIENT_SERVER_VERSION >> 24) & 0xFF) != s[0] ||
      ((CLIENT_SERVER_VERSION >> 16) & 0xFF) != s[1] ||
      ((CLIENT_SERVER_VERSION >>  8) & 0xFF) != s[2] ||
      ((CLIENT_SERVER_VERSION      ) & 0xFF) != s[3]) {
    t_print("%s: Wrong Client/Server version number\n", __func__);
    close(cl_sock_tcp);
    return -4;
  }
  if (recv_tcp(cl_sock_tcp, (char *)s, SHA512_DIGEST_LENGTH) < 0) {
    t_print("%s: Could not receive Challenge\n", __func__);
    close(cl_sock_tcp);
    return -1;
  }
  generate_pwd_hash(s, sha, pwd);
  send_tcp(cl_sock_tcp, (char *)sha, SHA512_DIGEST_LENGTH);
  if (recv_tcp(cl_sock_tcp, (char *)s, 1) < 0) {
    t_print("%s: Could not receive pwd Receipt\n", __func__);
    close(cl_sock_tcp);
    return -1;
  }
  if (*s != 0x7F) {
    t_print("%s: Server did not accept password\n", __func__);
    close(cl_sock_tcp);
    return -5;
  }
  snprintf(server_host, sizeof(server_host), "%s:%d", host, port);
  //
  // Negotiate Audio compression. We first check if we can initialise
  // the Opus codecs, and then send what we want. The server then
  // tries to initialise its codecs as well, and sends back what he can.
  //
  switch (audio_compression) {
  case 0:
  default:
    // No compression (PCM)
    tx_opus_enc = NULL;
    opus_dec[0] = NULL;
    opus_dec[1] = NULL;
    break;
  case 1:
    // application = VOIP
    // bitrate     = 32000
    // complexity  = 5
    // signal      = voice
    tx_opus_enc = opus_encoder_create(OPUS_SAMPLE_RATE, 1, OPUS_APPLICATION_VOIP, &err);
    if (err != OPUS_OK || tx_opus_enc == NULL) {
      t_print("TX Opus encoder create failed: %s\n", opus_strerror(err));
      tx_opus_enc = NULL;
    } else {
      opus_encoder_ctl(tx_opus_enc, OPUS_SET_BITRATE(32000));
      opus_encoder_ctl(tx_opus_enc, OPUS_SET_COMPLEXITY(5));
      opus_encoder_ctl(tx_opus_enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    }
    break;
  case 2:
    // application = AUDIO
    // bitrate     = 64000
    // complexity  = 5
    // signal      = music
    tx_opus_enc = opus_encoder_create(OPUS_SAMPLE_RATE, 1, OPUS_APPLICATION_AUDIO, &err);
    if (err != OPUS_OK || tx_opus_enc == NULL) {
      t_print("TX Opus encoder create failed: %s\n", opus_strerror(err));
      tx_opus_enc = NULL;
    } else {
      opus_encoder_ctl(tx_opus_enc, OPUS_SET_BITRATE(64000));
      opus_encoder_ctl(tx_opus_enc, OPUS_SET_COMPLEXITY(5));
      opus_encoder_ctl(tx_opus_enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));
    }
    break;
  case 3:
    // application = AUDIO
    // bitrate     = 64000
    // complexity  = 5
    // signal      = music
    tx_opus_enc = opus_encoder_create(OPUS_SAMPLE_RATE, 1, OPUS_APPLICATION_AUDIO, &err);
    if (err != OPUS_OK || tx_opus_enc == NULL) {
      t_print("TX Opus encoder create failed: %s\n", opus_strerror(err));
      tx_opus_enc = NULL;
    } else {
      opus_encoder_ctl(tx_opus_enc, OPUS_SET_BITRATE(96000));
      opus_encoder_ctl(tx_opus_enc, OPUS_SET_COMPLEXITY(5));
      opus_encoder_ctl(tx_opus_enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));
    }
  }
  for (int id = 0; id < 2; id++) {
    opus_dec[id] = opus_decoder_create(OPUS_SAMPLE_RATE, 1, &err);
    if (err != OPUS_OK) {
      t_print("Opus decoder failed: %s\n", opus_strerror(err));
      opus_dec[id] = NULL;
    } else {
      t_print("Opus decoder initialised for RX%d\n", id + 1);
    }
  }
  if (!tx_opus_enc || !opus_dec[0] || !opus_dec[1]) {
    // This will prevent any OPUS en- or decoding
    audio_compression = 0;
  }
  *s = 0x40 + audio_compression;
  send_tcp(cl_sock_tcp, (char *)s, 1);
  if (recv_tcp(cl_sock_tcp, (char *)s, 1) < 0) {
    t_print("%s: Could not receive AudioCompression Receipt\n", __func__);
    close(cl_sock_tcp);
    return -1;
  }
  audio_compression = *s & 0x3F;
  switch (audio_compression) {
  case 0:
    t_print("%s: No Audio Compression used.\n", __func__);
    break;
  case 1:
    t_print("%s: 32 kbps VOICE Compression used.\n", __func__);
    break;
  case 2:
    t_print("%s: 64 kbps AUDIO Compression used.\n", __func__);
    break;
  }
  //
  // Open UDP socket.
  //
  if ((cl_sock_udp = socket(AF_INET, SOCK_DGRAM, 0)) < 0) {
    t_perror("Client: UDP socket");
    close(cl_sock_tcp);
    return -1;
  }
  //
  // "connect" the UDP socket, that is, associate it with the server addr/port.
  // This implies we must use "send" rather than "sentto" on this socket
  //
  if (connect(cl_sock_udp, (struct sockaddr *)&server_address, sizeof(server_address)) < 0) {
    t_perror("Client UDP connect");
  }
  //
  // Wait shortly before sending first UDP packet, to allow the server setting up
  // the UDP port. This is almost never necessary, but hit me when debugging and
  // running client and server on the same machine.
  //
  usleep(100000);
  if (send(cl_sock_udp, sha, SHA512_DIGEST_LENGTH, 0) < 0) {
    t_perror("Client: UDP test packet");
    close(cl_sock_tcp);
    close(cl_sock_udp);
    return -1;
  }
  //
  // Start TCP thread. This thread will start the radio if it gets
  // the START_RADIO command.
  // UDP and CW thread will be created at the end of radio_client_start()
  //
  g_thread_new("remote_client_tcp", client_tcp_thread, &server_host);
  return 0;
}

//
// In remote operation, this thread is called instead of
// tx_add_mic_sample. It fires exactly every 2 msec,
// and then calls for 96 microphone samples which it puts into
// a buffer. When this is full (after possible compression), it
// is sent to the server.
//
static gpointer remote_txaudio_thread(gpointer data) {
  TRANSMITTER *tx = (TRANSMITTER *) data;
  struct timespec ts;
  opus_int16 tx_pcm_buf[OPUS_FRAME_SIZE];
  int        tx_pcm_idx = 0;
  int txaudio_buffer_index = 0;
  TXAUDIO_DATA txaudio_data;
  if (transmitter == NULL || cl_sock_udp < 0 ) { return NULL; } // PARANOIA
  clock_gettime(CLOCK_MONOTONIC, &ts);
  for (;;) {
    vox_max2 = vox_max1;
    vox_max1 = 0.0;
    for (int i = 0; i < 96; i++) {
      double sample = 0.0;
      int txmode = vfo_get_tx_mode();
      int cwmode = (txmode == modeCWL || txmode == modeCWU || tx->tune || tx->twotone || tx->txnoise);
      if (tx->local_audio) {
        sample = audio_get_next_mic_sample(tx);
      }
#ifdef TCI
      //
      // This overwrites _sample if TCI audio is available
      //
      if (tci_audio_tx_active) {
        sample = tci_get_next_mic_sample();
      }
#endif
      //
      // VOX START
      //
      if (cwmode) {
        vox_triggered = 0;
        vox_count = 0;
        sample = 0.0;
      }
      //
      // Set vox_max1/2 even when VOX is not enabled
      //
      double amplitude = fabs(sample);
      if (amplitude > vox_max1) {
        vox_max1 = amplitude;
      }
      if (vox_enabled) {
        if (amplitude > vox_threshold) {
          if (!vox_triggered) {
            g_idle_add(ext_radio_set_mox, GINT_TO_POINTER(1));
            vox_triggered = 1;
          }
          if (vox_hang > vox_min_hang) {
            vox_count = (int)(vox_hang * 48);
          } else {
            vox_count = (int)(vox_min_hang * 48);
          }
        } else if (vox_count > 0) {
          vox_count--;
          if (vox_count == 0) {
            g_idle_add(ext_radio_set_mox, GINT_TO_POINTER(0));
            vox_triggered = 0;
          }
        }
      }
      //
      // VOX END
      //
      if (tx_opus_enc) {
        //
        // Put sample into OPUS buffer.
        // If this if full, compress and send it.
        //
        tx_pcm_buf[tx_pcm_idx++] = (opus_int16)(sample * 32767.0);
        if (tx_pcm_idx >= OPUS_FRAME_SIZE) {
          if ((radio_is_transmitting() || vox_triggered) && !cwmode) {
            //
            // The actual transmission of the mic audio samples only takes  place
            // if we *need* them (note VOX is handled locally)
            //
            static OPUS_AUDIO_DATA tx_pkt;
            SYNC(tx_pkt.header.sync);
            tx_pkt.header.data_type = to_16(INFO_TXAUDIO_OPUS);
            tx_pkt.header.b1 = 0;
            int nbytes = opus_encode(tx_opus_enc, tx_pcm_buf, OPUS_FRAME_SIZE, tx_pkt.payload, OPUS_MAX_PACKET);
            if (nbytes > 0) {
              tx_pkt.header.s1 = to_16(nbytes);
              int xferlen = (int)(sizeof(HEADER) + nbytes);
              if (send(cl_sock_udp, &tx_pkt, xferlen, 0) < 0) {
                perror("TXAUDIO_OPUS:UDP:SEND");
              }
            }
            tx_pcm_idx = 0;
          } else {
            //
            // Since we are NOT transmitting, delete first half of the buffer
            // so that if a RX/TX transition occurs, there  is "some" data available
            //
            memcpy(tx_pcm_buf, tx_pcm_buf + (OPUS_FRAME_SIZE / 2), (OPUS_FRAME_SIZE / 2) * sizeof(opus_int16));
            tx_pcm_idx = (OPUS_FRAME_SIZE / 2);
          }
        }
      } else {
        //
        // Put sample into small buffer, if full, send it.
        //
        int32_t s = (int32_t)(sample  * 32766.672 + 32767.5) - 32767;
        txaudio_data.samples[txaudio_buffer_index++] = to_16(s);
        if (txaudio_buffer_index >= AUDIO_DATA_SIZE) {
          if ((radio_is_transmitting() || vox_triggered) && !cwmode) {
            //
            // The actual transmission of the mic audio samples only takes  place
            // if we *need* them (note VOX is handled locally)
            //
            SYNC(txaudio_data.header.sync);
            txaudio_data.header.data_type = to_16(INFO_TXAUDIO);
            txaudio_data.header.s1 = to_16(txaudio_buffer_index);
            if (send(cl_sock_udp, &txaudio_data, sizeof(TXAUDIO_DATA), 0) < 0) {
              perror("TXAUDIO:UDP:SEND");
            }
            txaudio_buffer_index = 0;
          } else {
            //
            // Since we are NOT transmitting, delete first half of the buffer
            // so that if a RX/TX transition occurs, there  is "some" data available
            //
            memcpy(txaudio_data.samples, txaudio_data.samples + (AUDIO_DATA_SIZE / 2), (AUDIO_DATA_SIZE / 2) * sizeof(uint16_t));
            txaudio_buffer_index = (AUDIO_DATA_SIZE / 2);
          }
        }
      }
    }
    //
    // Advance time by 2 msec and wait until this is over
    //
    ts.tv_nsec += 2000000;
    if (ts.tv_nsec > 1000000000) {
      ts.tv_nsec -= 1000000000;
      ts.tv_sec += 1;
    }
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
  }
  return NULL;
}

//
// Not all VFO frequency updates generate a packet to be sent by the client.
// Instead, frequency updates are "collected" and sent out  (if necessary)
// every 100 milli seconds.
// We use this periodic job to send a heart beat every 15 sec.
//

void update_vfo_move(int v, long long hz, int round) {
  g_mutex_lock(&accumulated_mutex);
  accumulated_hz[v] += hz;
  accumulated_round[v] = round;
  g_mutex_unlock(&accumulated_mutex);
}

void update_vfo_step(int v, int steps) {
  g_mutex_lock(&accumulated_mutex);
  accumulated_steps[v] += steps;
  g_mutex_unlock(&accumulated_mutex);
}

static void send_vfo_move(int s, int id, long long hz, int round) {
  U64_COMMAND command;
  SYNC(command.header.sync);
  command.header.data_type = to_16(CMD_MOVE);
  command.header.b1 = id;
  command.header.b2 = round;
  command.u64 = to_64(hz);
  send_tcp(s, (char *)&command, sizeof(U64_COMMAND));
}

static int check_vfo(gpointer arg) {
  static int count = 0;
  if (count++ >= 10) {
    //
    // Send PING once per second, since the PONG coming
    // beack is then used to determine round-trip latency
    //
    send_ping(cl_sock_tcp);
    count = 0;
  }
  g_mutex_lock(&accumulated_mutex);
  for (int v = 0; v < 2; v++) {
    if (accumulated_steps[v] != 0) {
      send_vfo_step(cl_sock_tcp, v, accumulated_steps[v]);
      accumulated_steps[v] = 0;
    }
    if (accumulated_hz[v] != 0LL || accumulated_round[v]) {
      send_vfo_move(cl_sock_tcp, v, accumulated_hz[v], accumulated_round[v]);
      accumulated_hz[v] = 0LL;
      accumulated_round[v] = FALSE;
    }
  }
  g_mutex_unlock(&accumulated_mutex);
  return TRUE;
}

//
// Called from remote_start_radio() when it is done
//
void start_vfo_timer(void) {
  g_mutex_init(&accumulated_mutex);
  check_vfo_timer_id = gdk_threads_add_timeout_full(G_PRIORITY_HIGH_IDLE, 100, check_vfo, NULL, NULL);
}

////////////////////////////////////////////////////////////////////////////
//
// Functions to be run in the GTK idle queue. These functions have to
// deallocate the data provided to them at the end
//
////////////////////////////////////////////////////////////////////////////

static int client_info_display(gpointer ptr) {
  const DISPLAY_DATA *data  = (DISPLAY_DATA *)ptr;
  adc[0].overload = data->adc0_overload;
  adc[1].overload = data->adc1_overload;
  high_swr_seen = data->high_swr_seen;
  tx_fifo_overrun = data->tx_fifo_overrun;
  tx_fifo_underrun = data->tx_fifo_underrun;
  TxInhibit = data->TxInhibit;
  capture_state = data->capture_state;
  exciter_power = from_16(data->exciter_power);
  ADC0 = from_16(data->ADC0);
  ADC1 = from_16(data->ADC1);
  sequence_errors = from_16(data->sequence_errors);
  capture_record_pointer = from_32(data->capture_record_pointer);
  capture_replay_pointer = from_32(data->capture_replay_pointer);
  if (transmitter != NULL) {
    int old = transmitter->out_of_band;
    transmitter->out_of_band = data->tx_oob;
    if (old != transmitter->out_of_band) {
      //
      // If oob flag has changed, we must do a VFO update
      //
      g_idle_add(ext_vfo_update, NULL);
    }
    if (data->txzero && transmitter->drive > 0.4) {
      //
      // This happens after an "SWR alarm" event
      //
      radio_set_drive(0.0);
    }
  }
  g_free(ptr);
  return G_SOURCE_REMOVE;
}

static int client_spectrum(gpointer ptr) {
  SPECTRUM_DATA *data = (SPECTRUM_DATA *)ptr;
  int type = from_16(data->header.data_type);
  uint8_t specbuf[SPECTRUM_DATA_SIZE];
  //
  // We load the current VFO frequencies on top of the spectrum data packets,
  // so we can apply this info *before* drawing the spectrum. Normally the
  // data should not have changed.
  //
  long long frequency_a = from_64(data->vfo_a_freq);
  long long frequency_b = from_64(data->vfo_b_freq);
  long long ctun_frequency_a = from_64(data->vfo_a_ctun_freq);
  long long ctun_frequency_b = from_64(data->vfo_b_ctun_freq);
  long long offset_a = from_64(data->vfo_a_offset);
  long long offset_b = from_64(data->vfo_b_offset);
  if (vfo[VFO_A].frequency != frequency_a || vfo[VFO_B].frequency != frequency_b
      || vfo[VFO_A].ctun_frequency != ctun_frequency_a || vfo[VFO_B].ctun_frequency != ctun_frequency_b
      || vfo[VFO_A].offset != offset_a || vfo[VFO_B].offset != offset_b) {
    vfo[VFO_A].frequency = frequency_a;
    vfo[VFO_B].frequency = frequency_b;
    vfo[VFO_A].ctun_frequency = ctun_frequency_a;
    vfo[VFO_B].ctun_frequency = ctun_frequency_b;
    vfo[VFO_A].offset = offset_a;
    vfo[VFO_B].offset = offset_b;
    g_idle_add(ext_vfo_update, NULL);
  }
  int width = from_16(data->width);
  if (type == INFO_RX_SPECTRUM && data->id < receivers) {
    int id = data->id;
    RECEIVER *rx = receiver[id];
    rx->cA = from_double(data->cA);
    rx->cB = from_double(data->cB);
    rx->cAp = from_double(data->cAp);
    rx->cBp = from_double(data->cBp);
    rx->rxlvl = from_double(data->rxlvl);
    rx->curragc = from_double(data->curragc);
    rx->currout = from_double(data->currout);
    rx->pixels_available = data->avail;
    g_mutex_lock(&rx->display_mutex);
    if (width == rx->width && rx->pixel_samples != NULL && rx->pixels > 0 && rx->displaying) {
      if (data->compressed) {
        int rc;
        int len = from_16(data->compressed_width);
        uLongf destLen = SPECTRUM_DATA_SIZE;
        uLongf sourceLen = len;
        rc = uncompress(specbuf, &destLen, data->sample, sourceLen);
        int num = destLen;
        if (rc < 0 || num != width) {
          t_print("%s: %d --> %d (w=%d, ret=%d)\n", __func__, len, num, width, rc);
        } else {
          for (int i = 0; i < width; i++) {
            rx->pixel_samples[i] = (float)((int)specbuf[i] - 200);
          }
        }
      } else {
        for (int i = 0; i < rx->width; i++) {
          rx->pixel_samples[i] = (float)((int)data->sample[i] - 200);
        }
      }
      if (rx->display_panadapter) {
        rx_panadapter_update(rx);
      }
      if (rx->display_waterfall) {
        waterfall_update(rx);
      }
    }
    g_mutex_unlock(&rx->display_mutex);
    if (rx == active_receiver) {
      rxmeter_update(rx->fps, rx->rxlvl, vox_get_peak(), rx->curragc, rx->currout);
    }
  }
  if (type == INFO_TX_SPECTRUM && transmitter != NULL) {
    TRANSMITTER *tx = transmitter;
    tx->alc = from_double(data->alc);
    tx->micpeak = from_double(data->micpeak);
    tx->outavg = from_double(data->outavg);
    tx->fwd = from_double(data->fwd);
    tx->swr = from_double(data->swr);
    g_mutex_lock(&tx->display_mutex);
    if (width == tx->width && tx->pixel_samples != NULL && tx->displaying && tx->pixels > 0 && tx->display_panadapter) {
      if (data->compressed) {
        int rc;
        int len = from_16(data->compressed_width);
        uLongf destLen = SPECTRUM_DATA_SIZE;
        uLongf sourceLen = len;
        rc = uncompress(specbuf, &destLen, data->sample, sourceLen);
        int num = destLen;
        if (rc < 0 || num != width) {
          t_print("%s: %d --> %d (w=%d, ret=%d)\n", __func__, len, num, width, rc);
        } else {
          for (int i = 0; i < width; i++) {
            tx->pixel_samples[i] = (float)((int)specbuf[i] - 200);
          }
        }
      } else {
        for (int i = 0; i < tx->width; i++) {
          tx->pixel_samples[i] = (float)((int)data->sample[i] - 200);
        }
      }
      tx_panadapter_update(tx);
    }
    g_mutex_unlock(&tx->display_mutex);
    if (!duplex) {
      txmeter_update(tx->fps, tx->fwd, tx->alc, tx->swr, tx->micpeak, tx->outavg);
    }
  }
  g_free(ptr);
  return G_SOURCE_REMOVE;
}
////////////////////////////////////////////////////////////////////////////
//
// client_tcp_thread and client_udp_thread are running on the "remote"
// computer (which communicates with the server on the "local" computer)
//
// It receives a lot of data which is stored to get the proper menus etc.,
// but this data does not affect any radio operation (all of which runs
// on the "local" computer)
//
// The UDP thread receives the periodically sent data which should be
// discarded if the connection "hangs" for a short time. Currently this is
//  - RX audio
//  - RX and TX spectrum
//  - INFO_DISPLAY and INFO_PS data
//
// The TCP thread receives all messages that should not get lost, and that
// make sense to receive after a short "hang"
////////////////////////////////////////////////////////////////////////////

gpointer client_udp_thread(gpointer arg) {
  char *buffer;
  t_print("%s: Starting\n", __func__);
  buffer = g_new(char, 4096); // large enough
  for (;;) {
    int bytes_read = recvfrom(cl_sock_udp, buffer, 4096, 0, NULL, NULL);
    if (bytes_read < 12) { continue;}
    int type = ntohs(((HEADER *)buffer)->data_type);
    switch (type) {
    case INFO_RX_SPECTRUM:
    case INFO_TX_SPECTRUM:
      g_idle_add(client_spectrum, buffer);
      buffer = g_new(char, 4096);
      break;
    case INFO_DISPLAY:
      g_idle_add(client_info_display, buffer);
      buffer = g_new(char, 4096);
      break;
    case INFO_PS:
      if (transmitter != NULL) {
        const PS_DATA *psdata = (PS_DATA *)buffer;
        for (int i = 0; i < 16; i++) {
          transmitter->psinfo[i] = from_16(psdata->psinfo[i]);
        }
        transmitter->attenuation = from_16(psdata->attenuation);
        transmitter->ps_getmx = from_double(psdata->ps_getmx);
      }
      break;
    case INFO_RXAUDIO: {
      const RXAUDIO_DATA *rxdata = (RXAUDIO_DATA *)buffer;
      int id = rxdata->header.b1;
      RECEIVER *rx = receiver[id];
      int numsamples = from_16(rxdata->header.s1);
      //
      // Note CAPTURing is only done on the server side
      //
      for (int i = 0; i < numsamples; i++) {
        double left_sample = from_16(rxdata->samples[i]) * 0.00003051;
        double right_sample = left_sample;
        if (radio_is_transmitting() && (!duplex || mute_rx_while_transmitting)) {
          left_sample = 0.0;
          right_sample = 0.0;
        }
        if (rx->mute_radio || (rx != active_receiver && rx->mute_when_not_active)) {
          left_sample = 0.0;
          right_sample = 0.0;
        }
        if (rx->audio_channel == LEFT)  { right_sample = 0.0; }
        if (rx->audio_channel == RIGHT) { left_sample  = 0.0; }
#ifdef TCI
        if (tci_audio_rx_active[id]) {
          tci_audio_rx_sample(id, left_sample, right_sample);
        }
#endif
        if (rx->local_audio) {
          audio_write(rx, left_sample, right_sample);
        }
      }
    }
    break;
    case INFO_RXAUDIO_OPUS: {
      // Opus-encoded RX audio from server — decode and play
      const OPUS_AUDIO_DATA *pkt = (const OPUS_AUDIO_DATA *)buffer;
      int id = pkt->header.b1;
      if (id >= receivers) { break; }
      RECEIVER *rx = receiver[id];
      if (audio_compression) {
        opus_int16 pcm_out[OPUS_FRAME_SIZE * 2]; // why * 2, it is mono
        int encoded_bytes = from_16(pkt->header.s1);
        int nsamples = opus_decode(opus_dec[id], pkt->payload, encoded_bytes, pcm_out, OPUS_FRAME_SIZE, 0);
        for (int i = 0; i < nsamples; i++) {
          double left_sample  = pcm_out[i] * 0.000030517578125;
          double right_sample = left_sample;
          if (radio_is_transmitting() && (!duplex || mute_rx_while_transmitting)) {
            left_sample = right_sample = 0.0;
          }
          if (rx->mute_radio || (rx != active_receiver && rx->mute_when_not_active)) {
            left_sample = right_sample = 0.0;
          }
          if (rx->audio_channel == LEFT)  { right_sample = 0.0; }
          if (rx->audio_channel == RIGHT) { left_sample  = 0.0; }
#ifdef TCI
          if (tci_audio_rx_active[id]) {
            tci_audio_rx_sample(id, left_sample, right_sample);
          }
#endif
          if (rx->local_audio) {
            audio_write(rx, left_sample, right_sample);
          }
        }
      }
    }
    break;
    default:
      t_print("%s: unkown command\n", __func__);
      break;
    }
  }
  g_free(buffer);
  t_print("%s: Terminating\n", __func__);
  return NULL;
}

static gpointer client_tcp_thread(gpointer arg) {
  HEADER header;
  char *server = (char *)arg;
  static char title[256];
  //
  // Some settings/allocation must be made HERE
  //
  radio       = g_new(DISCOVERED, 1);
  transmitter = g_new(TRANSMITTER, 1);
  memset(radio,       0, sizeof(DISCOVERED));
  memset(transmitter, 0, sizeof(TRANSMITTER));
  RECEIVERS = 2;
  PS_TX_FEEDBACK = 2;
  PS_RX_FEEDBACK = 3;
  radio->network.address = server_address;
  for (int i = 0; i < 2; i++) {
    RECEIVER *rx = receiver[i] = g_new(RECEIVER, 1);
    memset(rx, 0, sizeof(RECEIVER));
    g_mutex_init(&rx->display_mutex);
    g_mutex_init(&rx->mutex);
    rx->id = i;
    rx->pixel_samples = NULL;
    rx->audio_handle = NULL;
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
    rx->display_filled = 0;
    rx->display_gradient = 0;
    rx->local_audio = 0;
    snprintf(rx->audio_name, sizeof(rx->audio_name), "NO AUDIO");
    rx->mute_when_not_active = 0;
    rx->mute_radio = 0;
    rx->audio_channel = STEREO;
  }
  active_receiver = receiver[0];
  g_mutex_init(&transmitter->display_mutex);
  transmitter->id = 8;
  transmitter->display_filled = 0;
  transmitter->display_fill_border = 0;
  transmitter->display_panadapter = 1;
  transmitter->display_waterfall = 0;
  transmitter->panadapter_high = 0;
  transmitter->panadapter_low = -70;
  transmitter->panadapter_step = 10;
  transmitter->panadapter_peaks_on = 0;
  transmitter->panadapter_num_peaks = 4;  // if the typical application is a two-tone test we need four
  transmitter->panadapter_ignore_range_divider = 24;
  transmitter->panadapter_hide_noise_filled = 1;
  transmitter->panadapter_peaks_in_passband_filled = 0;
  transmitter->displaying = 0;
  transmitter->dialog_x = -1;
  transmitter->dialog_y = -1;
  transmitter->dialog = NULL;
  transmitter->local_audio = 0;
  transmitter->audio_handle = NULL;
  snprintf(transmitter->audio_name, sizeof(transmitter->audio_name), "%s", "NO AUDIO");
  if (protocol == ORIGINAL_PROTOCOL || protocol == NEW_PROTOCOL) {
    RECEIVER *rx = receiver[PS_RX_FEEDBACK] = g_new(RECEIVER, 1);
    memset(rx, 0, sizeof(RECEIVER));
    rx->id = PS_RX_FEEDBACK;
  }
  for (;;) {
    int type;
    int bytes_read;
    bytes_read = recv_tcp(cl_sock_tcp, (char *)&header, sizeof(HEADER));
    if (bytes_read <= 0) {
      t_print("%s: ReadErr for HEADER\n", __func__);
      goto ReadErr;
    }
    if (memcmp(header.sync, syncbytes, sizeof(syncbytes))  != 0) {
      t_print("%s: header.sync mismatch: %02x %02x %02x %02x\n", __func__,
              header.sync[0],
              header.sync[1],
              header.sync[2],
              header.sync[3]);
      int syncs = 0;
      uint8_t c;
      while (syncs != sizeof(syncbytes)) {
        bytes_read = recv_tcp(cl_sock_tcp, (char *)&c, 1);
        if (bytes_read <= 0) {
          t_print("%s: ReadErr for HEADER RESYNC\n", __func__);
          goto ReadErr;
        }
        if (c == syncbytes[syncs]) {
          syncs++;
        } else {
          syncs = 0;
        }
      }
      if (recv_tcp(cl_sock_tcp, (char *)&header + sizeof(header.sync), sizeof(HEADER) - sizeof(header.sync)) <= 0) {
        goto ReadErr;
      }
      t_print("%s: Re-SYNC was successful!\n", __func__);
    }
    type = from_16(header.data_type);
    //
    // In the following switch statement, process selected commands immediately
    // but delegate others to functions executed in the GTK idle thread
    //
    // Note: INFO_DISPLAY, INFO_PS, INFO_RXAUDIO, INFO_RX_SPECTRUM, INFO_TX_SPECTRUM
    //       are now handled by the UDP receiving thread
    //
    switch (type) {
    case INFO_MEMORY: {
      // sent by the server upon initialisation, and as a response to a send_store()
      // executed from the client's MEMORY menu.
      MEMORY_DATA data;
      if (recv_tcp(cl_sock_tcp, (char *)&data + sizeof(HEADER), sizeof(MEMORY_DATA) - sizeof(HEADER)) < 0) { goto ReadErr; }
      int index = data.index;
      mem[index].sat_mode           = data.sat_mode;
      mem[index].ctun               = data.ctun;
      mem[index].mode               = data.mode;
      mem[index].filter             = data.filter;
      mem[index].bd                 = data.bd;
      mem[index].alt_ctun           = data.alt_ctun;
      mem[index].alt_mode           = data.alt_mode;
      mem[index].alt_filter         = data.alt_filter;
      mem[index].alt_bd             = data.alt_bd;
      mem[index].ctcss_enabled      = data.ctcss_enabled;
      mem[index].ctcss              = data.ctcss;
      mem[index].deviation          = from_16(data.deviation);
      mem[index].alt_deviation      = from_16(data.alt_deviation);
      mem[index].frequency          = from_64(data.frequency);
      mem[index].ctun_frequency     = from_64(data.ctun_frequency);
      mem[index].alt_frequency      = from_64(data.alt_frequency);
      mem[index].alt_ctun_frequency = from_64(data.alt_ctun_frequency);
    }
    break;
    case INFO_BAND: {
      // send by the server upon initialization, and after changing the filter board
      BAND_DATA data;
      if (recv_tcp(cl_sock_tcp, (char *)&data + sizeof(HEADER), sizeof(BAND_DATA) - sizeof(HEADER)) < 0) { goto ReadErr; }
      if (data.band > BANDS + XVTRS) {
        t_print("%s: WARNING: band data received for b=%d, too large.\n", __func__, data.band);
        break;
      }
      BAND *band = band_get_band(data.band);
      if (data.current > band->bandstack->entries) {
        t_print("%s: WARNING: band stack too large for b=%d, s=%d.\n", __func__, data.band, data.current);
        break;
      }
      snprintf(band->title, sizeof(band->title), "%s", data.title);
      band->OCrx = data.OCrx;
      band->OCtx = data.OCtx;
      band->RxAntenna = data.RxAntenna;
      band->TxAntenna = data.TxAntenna;
      band->disablePA = data.disablePA;
      band->bandstack->current_entry = data.current;
      band->gaincalib = from_16(data.gaincalib);
      band->pa_calibration = from_double(data.pa_calibration);
      band->frequencyMin = from_64(data.frequencyMin);
      band->frequencyMax = from_64(data.frequencyMax);
      band->frequencyLO  = from_64(data.frequencyLO);
      band->errorLO  = from_64(data.errorLO);
    }
    break;
    case INFO_BANDSTACK: {
      // sent by the server upon initialisation, and as a response to changing the band, the bandstack, or the region
      BANDSTACK_DATA data;
      if (recv_tcp(cl_sock_tcp, (char *)&data + sizeof(HEADER), sizeof(BANDSTACK_DATA) - sizeof(HEADER)) < 0) { goto ReadErr; }
      if (data.band > BANDS + XVTRS) {
        t_print("%s: WARNING: band data received for b=%d, too large.\n", __func__, data.band);
        break;
      }
      BAND *band = band_get_band(data.band);
      if (data.stack > band->bandstack->entries) {
        t_print("%s: WARNING: band stack too large for b=%d, s=%d.\n", __func__, data.band, data.stack);
        break;
      }
      BANDSTACK_ENTRY *entry = band->bandstack->entry;
      entry += data.stack;
      entry->mode = data.mode;
      entry->filter = data.filter;
      entry->ctun = data.ctun;
      entry->ctcss_enabled = data.ctcss_enabled;
      entry->ctcss = data.ctcss_enabled;
      entry->deviation = from_16(data.deviation);
      entry->frequency =  from_64(data.frequency);
      entry->ctun_frequency = from_64(data.ctun_frequency);
    }
    break;
    case INFO_RADIO: {
      // sent by the server upon initialisation, and as a response to changing the filter board or the ANAN10 button,
      RADIO_DATA data;
      if (recv_tcp(cl_sock_tcp, (char *)&data + sizeof(HEADER), sizeof(RADIO_DATA) - sizeof(HEADER)) < 0) { goto ReadErr; }
      snprintf(radio->name, sizeof(radio->name), "%s", data.name);
      locked = data.locked;
      have_rx_gain = data.have_rx_gain;
      protocol = radio->protocol = data.protocol;
      radio->supported_receivers = from_16(data.supported_receivers);
      receivers = data.receivers;
      filter_board = data.filter_board;
      enable_auto_tune = data.enable_auto_tune;
      new_pa_board = data.new_pa_board;
      region = data.region;
      radio_change_region(region);
      atlas_penelope = data.atlas_penelope;
      atlas_clock_source_10mhz = data.atlas_clock_source_10mhz;
      atlas_clock_source_128mhz = data.atlas_clock_source_128mhz;
      atlas_mic_source = data.atlas_mic_source;
      atlas_janus = data.atlas_janus;
      hl2_audio_codec = data.hl2_audio_codec;
      anan10E = data.anan10E;
      tx_out_of_band_allowed = data.tx_out_of_band_allowed;
      pa_enabled = data.pa_enabled;
      OCtune = data.OCtune;
      mute_rx_while_transmitting = data.mute_rx_while_transmitting;
      split = data.split;
      sat_mode = data.sat_mode;
      duplex = data.duplex;
      have_rx_gain = data.have_rx_gain;
      have_rx_att = data.have_rx_att;
      have_alex_att = data.have_alex_att;
      have_preamp = data.have_preamp;
      have_dither = data.have_dither;
      have_saturn_xdma = data.have_saturn_xdma;
      rx_stack_horizontal = data.rx_stack_horizontal;
      n_adc = data.n_adc;
      diversity_enabled = data.diversity_enabled;
      div_auto_mode = data.div_auto_mode;
      soapy_iqswap = data.soapy_iqswap;
      radio->soapy.rx[0].antennas = data.soapy_rx1_antennas;
      radio->soapy.rx[1].antennas = data.soapy_rx2_antennas;
      radio->soapy.tx.antennas = data.soapy_tx_antennas;
      radio->soapy.rx[0].gains = data.soapy_rx1_gains;
      radio->soapy.rx[1].gains = data.soapy_rx2_gains;
      radio->soapy.tx.gains = data.soapy_tx_gains;
      radio->soapy.tx_channels = data.soapy_tx_channels;
      radio->soapy.rx[0].has_automatic_gain = data.soapy_rx1_has_automatic_gain;
      radio->soapy.rx[1].has_automatic_gain = data.soapy_rx2_has_automatic_gain;
      //
      memcpy(radio->soapy.hardware_key, data.soapy_hardware_key, 64);
      memcpy(radio->soapy.driver_key, data.soapy_driver_key, 64);
      for (int i = 0; i < radio->soapy.rx[0].antennas; i++) {
        memcpy(radio->soapy.rx[0].antenna[i], data.soapy_rx1_antenna[i], 64);
      }
      for (int i = 0; i < radio->soapy.rx[1].antennas; i++) {
        memcpy(radio->soapy.rx[1].antenna[i], data.soapy_rx2_antenna[i], 64);
      }
      for (int i = 0; i < radio->soapy.tx.antennas; i++) {
        memcpy(radio->soapy.tx.antenna[i], data.soapy_tx_antenna[i], 64);
      }
      for (int i = 0; i < radio->soapy.rx[0].gains; i++) {
        memcpy(radio->soapy.rx[0].gain_elem_name[i], data.soapy_rx1_gain_elem_name[i], 64);
      }
      for (int i = 0; i < radio->soapy.rx[1].gains; i++) {
        memcpy(radio->soapy.rx[1].gain_elem_name[i], data.soapy_rx2_gain_elem_name[i], 64);
      }
      for (int i = 0; i < radio->soapy.tx.gains; i++) {
        memcpy(radio->soapy.tx.gain_elem_name[i], data.soapy_tx_gain_elem_name[i], 64);
      }
      //
      ptt_delay = from_16(data.ptt_delay);
      pa_power = from_16(data.pa_power);
      OCfull_tune_time = from_16(data.OCfull_tune_time);
      OCmemory_tune_time = from_16(data.OCmemory_tune_time);
      cw_keyer_sidetone_frequency = from_16(data.cw_keyer_sidetone_frequency);
      rx_gain_calibration = from_16(data.rx_gain_calibration);
      device = radio->device = from_16(data.device);
      //
      drive_min = from_double(data.drive_min);
      drive_max = from_double(data.drive_max);
      drive_digi_max = from_double(data.drive_digi_max);
      man_div_gain = from_double(data.man_div_gain);
      man_div_phase = from_double(data.man_div_phase);
      for (int i = 0; i < 11; i++) {
        pa_trim[i] = from_double(data.pa_trim[i]);
      }
      radio->soapy.rx[0].gain_step = from_double(data.soapy_rx1_gain_step);
      radio->soapy.rx[0].gain_min  = from_double(data.soapy_rx1_gain_min );
      radio->soapy.rx[0].gain_max  = from_double(data.soapy_rx1_gain_max );
      radio->soapy.rx[1].gain_step = from_double(data.soapy_rx2_gain_step);
      radio->soapy.rx[1].gain_min  = from_double(data.soapy_rx2_gain_min );
      radio->soapy.rx[1].gain_max  = from_double(data.soapy_rx2_gain_max );
      radio->soapy.tx.gain_step = from_double(data.soapy_tx_gain_step);
      radio->soapy.tx.gain_min  = from_double(data.soapy_tx_gain_min );
      radio->soapy.tx.gain_max  = from_double(data.soapy_tx_gain_max );
      for (int i = 0; i < radio->soapy.rx[0].gains; i++) {
        radio->soapy.rx[0].gain_elem_step[i] = from_double(data.soapy_rx1_gain_elem_step[i]);
        radio->soapy.rx[0].gain_elem_min [i] = from_double(data.soapy_rx1_gain_elem_min [i]);
        radio->soapy.rx[0].gain_elem_max [i] = from_double(data.soapy_rx1_gain_elem_max [i]);
      }
      for (int i = 0; i < radio->soapy.rx[1].gains; i++) {
        radio->soapy.rx[1].gain_elem_step[i] = from_double(data.soapy_rx2_gain_elem_step[i]);
        radio->soapy.rx[1].gain_elem_min [i] = from_double(data.soapy_rx2_gain_elem_min [i]);
        radio->soapy.rx[1].gain_elem_max [i] = from_double(data.soapy_rx2_gain_elem_max [i]);
      }
      for (int i = 0; i < radio->soapy.tx.gains; i++) {
        radio->soapy.tx.gain_elem_step[i] = from_double(data.soapy_tx_gain_elem_step[i]);
        radio->soapy.tx.gain_elem_min [i] = from_double(data.soapy_tx_gain_elem_min [i]);
        radio->soapy.tx.gain_elem_max [i] = from_double(data.soapy_tx_gain_elem_max [i]);
      }
      //
      frequency_calibration = from_16(data.frequency_calibration);
      soapy_radio_sample_rate = from_32(data.soapy_radio_sample_rate);
      radio->frequency_min = from_64(data.radio_frequency_min);
      radio->frequency_max = from_64(data.radio_frequency_max);
      if (protocol == SOAPYSDR_PROTOCOL) {
        radio->soapy.sample_rate = soapy_radio_sample_rate;
      }
      snprintf(title, sizeof(title), "piHPSDR: %s remote at %s", radio->name, server);
      g_idle_add(ext_set_title, (gpointer)title);
    }
    break;
    case INFO_ADC: {
      // sent by the server upon initialisation and after applying band settings
      ADC_DATA data;
      if (recv_tcp(cl_sock_tcp, (char *)&data + sizeof(HEADER), sizeof(ADC_DATA) - sizeof(HEADER)) < 0) { goto ReadErr; }
      int i = data.adc;
      adc[i].preamp = data.preamp;
      adc[i].dither = data.dither;
      adc[i].random = data.random;
      adc[i].antenna = data.antenna;
      adc[i].alex_attenuation = data.alex_attenuation;
      adc[i].filter_bypass = data.filter_bypass;
      adc[i].antenna = from_16(data.antenna);
      adc[i].attenuation = from_16(data.attenuation);
      adc[i].gain = from_double(data.gain);
      adc[i].min_gain = from_double(data.min_gain);
      adc[i].max_gain = from_double(data.max_gain);
      if (active_receiver->adc == i) {
        g_idle_add(sliders_attenuation, GINT_TO_POINTER(100 + active_receiver->adc));
        g_idle_add(sliders_rf_gain, GINT_TO_POINTER(100 + active_receiver->adc));
      }
    }
    break;
    case INFO_RECEIVER: {
      // sent by the server upon initialisation and as a response to many things (CMD_STEP, CMD_RCL,
      // CMD_NOISE, CMD_BANDSTACK, CMD_BAND_SEL, CMD_MODE, CMD_SPLIT, CMD_VFO_A_TO_B,
      // CMD_VFO_B_TO_A, CMD_VFO_SWAP, CMD_RECEIVERS)
      RECEIVER_DATA data;
      if (recv_tcp(cl_sock_tcp, (char *)&data + sizeof(HEADER), sizeof(RECEIVER_DATA) - sizeof(HEADER)) < 0) { goto ReadErr; }
      int id = data.id;
      RECEIVER *rx = receiver[id];
      rx->id                      = id;
      rx->adc                     = data.adc;
      rx->agc                     = data.agc;
      rx->nb                      = data.nb;
      rx->nb2_mode                = data.nb2_mode;
      rx->nr                      = data.nr;
      rx->nr_agc                  = data.nr_agc;
      rx->nr2_gain_method         = data.nr2_gain_method;
      rx->nr2_npe_method          = data.nr2_npe_method;
      rx->nr2_post                = data.nr2_post;
      rx->nr2_post_taper          = data.nr2_post_taper;
      rx->nr2_post_nlevel         = data.nr2_post_nlevel;
      rx->nr2_post_factor         = data.nr2_post_factor;
      rx->nr2_post_rate           = data.nr2_post_rate;
      rx->nnr_model               = data.nnr_model;
      rx->nr4_noise_scaling_type  = data.nr4_noise_scaling_type;
      rx->anf                     = data.anf;
      rx->snb                     = data.snb;
      rx->display_detector_mode   = data.display_detector_mode;
      rx->display_average_mode    = data.display_average_mode;
      rx->zoom                    = data.zoom;
      rx->squelch_enable          = data.squelch_enable;
      rx->binaural                = data.binaural;
      rx->eq_enable               = data.eq_enable;
      rx->smetermode              = data.smetermode;
      rx->low_latency             = data.low_latency;
      rx->pan                     = data.pan;
      //
      rx->fps                     = from_16(data.fps);
      rx->filter_low              = from_16(data.filter_low);
      rx->filter_high             = from_16(data.filter_high);
      rx->deviation               = from_16(data.deviation);
      rx->width                   = from_16(data.width);
      rx->agc_custom_attack       = from_16(data.agc_custom_attack);
      rx->agc_custom_decay        = from_16(data.agc_custom_decay);
      rx->agc_custom_hang         = from_16(data.agc_custom_hang);
      rx->agc_custom_slope        = from_16(data.agc_custom_slope);
      //
      rx->cA                      = from_double(data.cA);
      rx->cB                      = from_double(data.cB);
      rx->cAp                     = from_double(data.cAp);
      rx->cBp                     = from_double(data.cBp);
      rx->squelch                 = from_double(data.squelch);
      rx->display_average_time    = from_double(data.display_average_time);
      rx->volume                  = from_double(data.volume);
      rx->agc_gain                = from_double(data.agc_gain);
      rx->agc_hang                = from_double(data.agc_hang);
      rx->agc_thresh              = from_double(data.agc_thresh);
      rx->agc_hang_threshold      = from_double(data.agc_hang_threshold);
      rx->nr2_trained_threshold   = from_double(data.nr2_trained_threshold);
      rx->nr2_trained_t2          = from_double(data.nr2_trained_t2);
      rx->nb_tau                  = from_double(data.nb_tau);
      rx->nb_hang                 = from_double(data.nb_hang);
      rx->nb_advtime              = from_double(data.nb_advtime);
      rx->nb_thresh               = from_double(data.nb_thresh);
      rx->nnr_floor               = from_double(data.nnr_floor);
      rx->nr4_reduction_amount    = from_double(data.nr4_reduction_amount);
      rx->nr4_smoothing_factor    = from_double(data.nr4_smoothing_factor);
      rx->nr4_whitening_factor    = from_double(data.nr4_whitening_factor);
      rx->nr4_noise_rescale       = from_double(data.nr4_noise_rescale);
      rx->nr4_post_threshold      = from_double(data.nr4_post_threshold);
      rx->notch_min_width         = from_double(data.notch_min_width);
      for (int i = 0; i < 3; i++) {
        rx->multi_notch_enable[i] = data.multi_notch_enable[i];
        rx->multi_notch_center[i] = from_double(data.multi_notch_center[i]);
        rx->multi_notch_width[i]  = from_double(data.multi_notch_width[i]);
      }
      for (int i = 0; i < 11; i++) {
        rx->eq_freq[i]            = from_double(data.eq_freq[i]);
        rx->eq_gain[i]            = from_double(data.eq_gain[i]);
      }
      rx->fft_size                = from_32(data.fft_size);
      rx->sample_rate             = from_32(data.sample_rate);
      if (protocol == ORIGINAL_PROTOCOL && id == 1) {
        rx->sample_rate           = receiver[0]->sample_rate;
      }
      if (id == active_receiver->id) {
        g_idle_add(sliders_af_gain, GINT_TO_POINTER(100 + id));
        g_idle_add(sliders_squelch, GINT_TO_POINTER(100 + id));
        g_idle_add(sliders_zoom, GINT_TO_POINTER(100 + id));
        g_idle_add(sliders_pan, GINT_TO_POINTER(100 + id));
        g_idle_add(sliders_agc_gain, GINT_TO_POINTER(100 + id));
      }
    }
    g_idle_add(ext_vfo_update, NULL);
    break;
    case INFO_TRANSMITTER: {
      static int remote_tx_audio_thread_started = 0;
      // sent by the server upon initialisation and as a response to many things (CMD_RCL,
      // CMD_BANDSTACK, CMD_BAND_SEL, CMD_MODE, CMD_SPLIT, CMD_VFO_A_TO_B,
      // CMD_VFO_B_TO_A, CMD_VFO_SWAP, CMD_CTCSS, CMD_AMCARRIER, CMD_TXMENU)
      TRANSMITTER_DATA data;
      if (recv_tcp(cl_sock_tcp, (char *)&data + sizeof(HEADER), sizeof(TRANSMITTER_DATA) - sizeof(HEADER)) < 0) { goto ReadErr; }
      //
      // When transmitter data is fully received, we can start the TX audio thread
      //
      transmitter->id                        = data.id;
      transmitter->dac                       = data.dac;
      transmitter->display_detector_mode     = data.display_detector_mode;
      transmitter->display_average_mode      = data.display_average_mode;
      transmitter->use_rx_filter             = data.use_rx_filter;
      transmitter->antenna                   = data.antenna;
      transmitter->puresignal                = data.puresignal;
      transmitter->feedback                  = data.feedback;
      transmitter->auto_on                   = data.auto_on;
      transmitter->ps_oneshot                = data.ps_oneshot;
      transmitter->ctcss_enabled             = data.ctcss_enabled;
      transmitter->ctcss                     = data.ctcss;
      transmitter->pre_emphasize             = data.pre_emphasize;
      transmitter->drive                     = data.drive;
      transmitter->tune_use_drive            = data.tune_use_drive;
      transmitter->tune_drive                = data.tune_drive;
      transmitter->compressor                = data.compressor;
      transmitter->cfc                       = data.cfc;
      transmitter->cfc_eq                    = data.cfc_eq;
      transmitter->dexp                      = data.dexp;
      transmitter->dexp_filter               = data.dexp_filter;
      transmitter->eq_enable                 = data.eq_enable;
      transmitter->alcmode                   = data.alcmode;
      transmitter->metermode                 = data.metermode;
      transmitter->swr_protection            = data.swr_protection;
      transmitter->phrot_enable              = data.phrot_enable;
      transmitter->phrot_reverse             = data.phrot_reverse;
      transmitter->phrot_stages              = data.phrot_stages;
      //
      transmitter->fps                       = from_16(data.fps);
      transmitter->dexp_filter_low           = from_16(data.dexp_filter_low);
      transmitter->dexp_filter_high          = from_16(data.dexp_filter_high);
      transmitter->dexp_trigger              = from_16(data.dexp_trigger);
      transmitter->dexp_exp                  = from_16(data.dexp_exp);
      transmitter->filter_low                = from_16(data.filter_low);
      transmitter->filter_high               = from_16(data.filter_high);
      transmitter->deviation                 = from_16(data.deviation);
      transmitter->width                     = from_16(data.width);
      transmitter->height                    = from_16(data.height);
      transmitter->attenuation               = from_16(data.attenuation);
      transmitter->default_filter_low        = from_16(data.tx_default_filter_low);
      transmitter->default_filter_high       = from_16(data.tx_default_filter_high);
      //
      transmitter->fft_size                  = from_32(data.fft_size);
      //
      transmitter->phrot_corner              = from_double(data.phrot_corner);
      transmitter->swr_alarm                 = from_double(data.swr_alarm);
      transmitter->dexp_tau                  = from_double(data.dexp_tau);
      transmitter->dexp_attack               = from_double(data.dexp_attack);
      transmitter->dexp_release              = from_double(data.dexp_release);
      transmitter->dexp_hold                 = from_double(data.dexp_hold);
      transmitter->dexp_hyst                 = from_double(data.dexp_hyst);
      transmitter->mic_gain                  = from_double(data.mic_gain);
      transmitter->compressor_level          = from_double(data.compressor_level);
      transmitter->display_average_time      = from_double(data.display_average_time);
      transmitter->am_carrier_level          = from_double(data.am_carrier_level);
      transmitter->ps_ampdelay               = from_double(data.ps_ampdelay);
      transmitter->ps_moxdelay               = from_double(data.ps_moxdelay);
      transmitter->ps_loopdelay              = from_double(data.ps_loopdelay);
      transmitter->ps_setpk                  = from_double(data.ps_setpk);
      for (int i = 0; i < 11; i++) {
        transmitter->eq_freq[i]                = from_double(data.eq_freq[i]);
        transmitter->eq_gain[i]                = from_double(data.eq_gain[i]);
        transmitter->cfc_freq[i]               = from_double(data.cfc_freq[i]);
        transmitter->cfc_lvl[i]                = from_double(data.cfc_lvl[i]);
        transmitter->cfc_post[i]               = from_double(data.cfc_post[i]);
      }
      vox_min_hang = transmitter->cfc ? 370.0 : 230.0;
      if (!remote_tx_audio_thread_started) {
        //
        // This thread can only be started if the TRANSMITTER data structure
        // is valid, but it must be started only once.
        //
        g_thread_new("remote_txaudio", remote_txaudio_thread, transmitter);
        remote_tx_audio_thread_started = 1;
      }
      g_idle_add(sliders_drive, GINT_TO_POINTER(100));
      g_idle_add(sliders_mic_gain, GINT_TO_POINTER(100));
      g_idle_add(sliders_cmpr, GINT_TO_POINTER(100));
      g_idle_add(ext_vfo_update, NULL);
    }
    break;
    case INFO_VFO: {
      // sent by the server upon initialisation and as a response to many things (CMD_FREQ, CMD_STEP,
      // CMD_MOVE, CMD_MOVETO, CMD_RCL, CMD_BANDSTACK, CMD_BAND_SEL, CMD_MODE, CMD_CTUN,
      // CMD_VFO_A_TO_B, CMD_VFO_B_TO_A, CMD_VFO_SWAP, CMD_RIT, CMD_XIT, CMD_RIT_STEP
      VFO_DATA vfo_data;
      if (recv_tcp(cl_sock_tcp, (char *)&vfo_data + sizeof(HEADER), sizeof(VFO_DATA) - sizeof(HEADER)) < 0) { goto ReadErr; }
      int v = vfo_data.vfo;
      vfo[v].band = vfo_data.band;
      vfo[v].bandstack = vfo_data.bandstack;
      vfo[v].mode = vfo_data.mode;
      vfo[v].filter = vfo_data.filter;
      vfo[v].ctun = vfo_data.ctun;
      vfo[v].rit_enabled = vfo_data.rit_enabled;
      vfo[v].xit_enabled = vfo_data.xit_enabled;
      vfo[v].cwAudioPeakFilter = vfo_data.cwAudioPeakFilter;
      //
      vfo[v].rit_step  = from_16(vfo_data.rit_step);
      vfo[v].xit_step  = from_16(vfo_data.xit_step);
      vfo[v].deviation  = from_16(vfo_data.deviation);
      //
      vfo[v].frequency = from_64(vfo_data.frequency);
      vfo[v].ctun_frequency = from_64(vfo_data.ctun_frequency);
      vfo[v].rit = from_64(vfo_data.rit);
      vfo[v].xit = from_64(vfo_data.xit);
      vfo[v].lo = from_64(vfo_data.lo);
      vfo[v].offset = from_64(vfo_data.offset);
      vfo[v].step   = from_64(vfo_data.step);
      //
      // If the RX1 and/or TX mode changed, possibly change local audio settings
      //
      if (old_rx1mode != vfo[0].mode) {
        int m = old_rx1mode = vfo[0].mode;
        RECEIVER *rx = receiver[0];
        if ((rx->local_audio != RXTXprofile[m].rx.local_audio) ||
            strcmp(rx->audio_name, RXTXprofile[m].rx.audio_name)) {
          if (rx->local_audio) {
            rx->local_audio = 0;
            audio_close_output(rx);
          }
          if (RXTXprofile[m].rx.local_audio) {
            snprintf(rx->audio_name, sizeof(rx->audio_name), "%s", RXTXprofile[m].rx.audio_name);
            if (audio_open_output(rx) < 0) {
              rx->local_audio = 0;
              t_print("%s: Open audio output failed\n", __func__);
            } else {
              rx->local_audio = 1;
            }
          }
        }
      }
      if (old_txmode != vfo_get_tx_mode()) {
        int m = old_txmode = vfo_get_tx_mode();
        if (transmitter->local_audio != RXTXprofile[m].tx.local_audio ||
            strncmp(transmitter->audio_name, RXTXprofile[m].tx.audio_name, sizeof(transmitter->audio_name))) {
          //
          // TX local audio settings in RXTXprofile differ from local settings:
          //
          if (transmitter->local_audio) {
            transmitter->local_audio = 0;
            audio_close_input(transmitter);
          }
          if (RXTXprofile[m].tx.local_audio) {
            snprintf(transmitter->audio_name, sizeof(transmitter->audio_name), "%s", RXTXprofile[m].tx.audio_name);
            if (audio_open_input(transmitter) < 0) {
              transmitter->local_audio = 0;
              t_print("%s: Open audio input failed\n", __func__);
            } else {
              transmitter->local_audio = 1;
            }
          }
        }
      }
      g_idle_add(ext_vfo_update, NULL);
    }
    break;
    case CMD_START_RADIO: {
      //
      // sent by the server once upon initialisation
      // so this is ignored if received a second time
      //
      if (!remote_started) {
        //
        // Init the "old" modes used to detect mode changes
        //
        old_rx1mode = vfo[0].mode;
        old_txmode = vfo_get_tx_mode();
        //
        // radio_client_start will eventually start the client threads
        // related to spectrum display and audio. Spawning off these
        // threads should be deferred until the radio is up and running.
        //
        g_idle_add(radio_client_start, (gpointer)server);
      }
    }
    break;
    case CMD_SAMPLE_RATE: {
      // sent by the server as a response to a CMD_SAMPLE_RATE
      U32_COMMAND cmd;
      if (recv_tcp(cl_sock_tcp, (char *)&cmd + sizeof(HEADER), sizeof(U32_COMMAND) - sizeof(HEADER)) < 0) { goto ReadErr; }
      int id = header.b1;
      receiver[id]->sample_rate = from_32(cmd.u32);
    }
    break;
    case CMD_LOCK: {
      // sent as a response to a CMD_LOCK
      locked = header.b1;
      g_idle_add(ext_vfo_update, NULL);
    }
    break;
    case CMD_SAT: {
      // sent as a response to a CMD_SAT
      sat_mode = header.b1;
      g_idle_add(ext_vfo_update, NULL);
    }
    break;
    case CMD_RECEIVERS: {
      // sent by the server as a response to a CMD_RECEIVERS
      int r = header.b1;
      g_idle_add(radio_client_change_receivers, GINT_TO_POINTER(r));
    }
    break;
    case CMD_FILTER_VAR: {
      // sent by the server upon initialisation
      int m = header.b1;
      int f = header.b2;
      filters[m][f].low = from_16(header.s1);
      filters[m][f].high = from_16(header.s2);
      g_idle_add(ext_vfo_update, NULL);
    }
    break;
    case CMD_RX_FILTER_CUT: {
      //
      // Sent by the server as a response to CMD_FILTER_VAR, CMD_FILTER_SEL, CMD_DEVIATION
      // On the client side, only used to set the RX filter edges
      //
      int id = header.b1;
      if (id < receivers) {
        receiver[id]->filter_low = from_16(header.s1);
        receiver[id]->filter_high = from_16(header.s2);
      }
      g_idle_add(ext_vfo_update, NULL);
    }
    break;
    case CMD_TX_FILTER_CUT: {
      //
      // Sent by the server as a response to CMD_FILTER_VAR, CMD_FILTER_SEL, CMD_DEVIATION
      // On the client side, only used to set the TX filter edges
      //
      if (transmitter != NULL) {
        transmitter->filter_low = from_16(header.s1);
        transmitter->filter_high = from_16(header.s2);
      }
      g_idle_add(ext_vfo_update, NULL);
    }
    break;
    case CMD_PAN: {
      //
      // Sent by the server as a response to CMD_FREQ, CMD_MOVE, CMD_MOVETO, CMD_ZOOM
      // (since these may change the PAN value)
      //
      int id = header.b1;
      receiver[id]->pan = header.b2;
      g_idle_add(sliders_pan, GINT_TO_POINTER(100 + id));
    }
    break;
    case CMD_AGC: {
      //
      // Server sends this at the end of rx_set_agc(). This way, new "hang" and "thresh" levels
      // are reported if the client has changed the AGC gain.
      // When using "AGC automatic gain", this can arrive unsolicited.
      //
      AGC_COMMAND agc_cmd;
      if (recv_tcp(cl_sock_tcp, (char *)&agc_cmd + sizeof(HEADER), sizeof(AGC_COMMAND) - sizeof(HEADER)) < 0) { goto ReadErr; }
      int id = agc_cmd.id;
      receiver[id]->agc_gain = from_double(agc_cmd.gain);
      receiver[id]->agc_hang = from_double(agc_cmd.hang);
      receiver[id]->agc_thresh = from_double(agc_cmd.thresh);
      receiver[id]->agc_hang_threshold = from_double(agc_cmd.hang_thresh);
      //
      receiver[id]->agc_custom_attack = from_16(agc_cmd.custom_attack);
      receiver[id]->agc_custom_decay  = from_16(agc_cmd.custom_decay );
      receiver[id]->agc_custom_hang   = from_16(agc_cmd.custom_hang  );
      receiver[id]->agc_custom_slope  = from_16(agc_cmd.custom_slope);
      //
      receiver[id]->agc = agc_cmd.agc;
    }
    break;
    case CMD_DIV_SETTINGS: {
      //
      // The radio owns the diversity settings. This arrives on connect *only*.
      //
      DIV_SETTINGS_COMMAND *command = g_new(DIV_SETTINGS_COMMAND, 1);
      command->header = header;
      if (recv_tcp(cl_sock_tcp, (char *)command + sizeof(HEADER), sizeof(DIV_SETTINGS_COMMAND) - sizeof(HEADER)) > 0) {
        g_idle_add(diversity_client_set_settings, command);
      } else {
        g_free(command);
      }
    }
    break;
    case INFO_DIVERSITY: {
      //
      // What the loop is measuring, on the server's periodic timer.
      //
      DIV_STATUS_DATA *info = g_new(DIV_STATUS_DATA, 1);
      info->header = header;
      if (recv_tcp(cl_sock_tcp, (char *)info + sizeof(HEADER), sizeof(DIV_STATUS_DATA) - sizeof(HEADER)) > 0) {
        g_idle_add(diversity_client_set_status, info);
      } else {
        g_free(info);
      }
    }
    break;
    case CMD_MOX: {
      //
      // Sent by the server as a response to a CMD_TOGGLE_MOX, CMD_MOX
      //
      g_idle_add(radio_client_set_mox, GINT_TO_POINTER(header.b1));
    }
    break;
    case CMD_TUNE: {
      //
      // Sent by the server as a response to a CMD_TOGGLE_TUNE, CMD_TUNE
      //
      g_idle_add(radio_client_set_tune, GINT_TO_POINTER(header.b1));
    }
    break;
    case CMD_TWOTONE: {
      //
      // Sent by the server as a response to a CMD_TWOTONE
      //
      g_idle_add(radio_client_set_twotone, GINT_TO_POINTER(header.b1));
      g_idle_add(radio_client_set_mox, GINT_TO_POINTER(header.b1));
    }
    break;
    case CMD_TXNOISE: {
      //
      // Sent by the server as a response to a CMD_TXNOISE
      //
      g_idle_add(radio_client_set_txnoise, GINT_TO_POINTER(header.b1));
      g_idle_add(radio_client_set_mox, GINT_TO_POINTER(header.b1));
    }
    break;
    case CMD_PONG: {
      // Server echoed our ping — measure RTT from sent timestamp in b1/b2
      struct timeval now;
      gettimeofday(&now, NULL);
      unsigned int now_ms = (unsigned int)((now.tv_sec * 1000UL + now.tv_usec / 1000) & 0xFFFF);
      unsigned int sent_ms = from_16(header.s1);
      int rtt = (int)((now_ms - sent_ms) & 0xFFFF);  // handles rollover
      if (rtt >= 0 && rtt < 5000) {
        remote_latency_ms = rtt;
      }
    }
    break;
    default:
      t_print("%s: Unknown type=%d\n", __func__, from_16(header.data_type));
      break;
    }
  }
ReadErr:
  //
  // If we lost connection and auto-reconnect is enabled, schedule a retry
  //
  if (remote_auto_reconnect && strlen(client_host) > 0 && remote_started) {
    char *av[5];
    char port[10];
    extern char **environ;
    snprintf(port, sizeof(port), "%d", client_port);
    av[0] = client_pgm;
    av[1] = "-client";
    av[2] = client_host;
    av[3] = port;
    av[4] = client_pwd;
    t_print("%s %s %s %s %s\n", av[0], av[1], av[2], av[3], av[4]);
    execle(av[0], av[0], av[1], av[2], av[3], av[4], NULL, environ);
  }
  return NULL;
}

