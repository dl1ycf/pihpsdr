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
#include <curl/curl.h>
#include <locale.h>
#include <math.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/resource.h>
#include <sys/utsname.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <ifaddrs.h>

#include <wdsp.h>    // only needed for WDSPwisdom() and wisdom_get_status()

#include "actions.h"
#include "appearance.h"
#include "audio.h"
#include "band.h"
#include "bandstack.h"
#include "css.h"
#include "discovery.h"
#include "discovered.h"
#include "ext.h"
#include "gpio.h"
#include "piHPSDR_logo.h"
#include "main.h"
#include "message.h"
#include "new_menu.h"
#include "new_protocol.h"
#include "old_protocol.h"
#include "property.h"
#include "radio.h"
#ifdef SATURN
  #include "saturnmain.h"
#endif
#ifdef SOAPYSDR
  #include "soapy_protocol.h"
#endif
#include "startup.h"
#include "test_menu.h"
#include "version.h"
#include "vfo.h"

struct utsname unameData;

GdkScreen *screen;
int display_size;
int display_width[6] = {0, 0, 640, 832, 1024, 1280};
int display_height[6] = {0, 0, 400, 500, 600, 720};
int this_monitor;

static GdkCursor *cursor_arrow;
static GdkCursor *cursor_watch;

GtkWidget *top_window = NULL;
GtkWidget *topgrid;
gulong keypress_signal_id = 0;

//
// data for automatic client start
//
char client_pgm[256];
char client_host[128];
char client_pwd[64];
int  client_port;
int  do_client = 0;

static GtkWidget *status_label;

void status_text(const char *text) {
  gtk_label_set_text(GTK_LABEL(status_label), text);
  usleep(100000);
  while (gtk_events_pending ()) {
    gtk_main_iteration ();
  }
}

static pthread_t wisdom_thread_id;
static int wisdom_running = 0;

static void* wisdom_thread(void *arg) {
  if (WDSPwisdom ((char *)arg)) {
    t_print("%s: WDSP wisdom file has been rebuilt.\n", __func__);
  } else {
    t_print("%s: Re-using existing WDSP wisdom file.\n", __func__);
  }
  wisdom_running = 0;
  return NULL;
}

// cppcheck-suppress constParameterCallback
static gboolean main_delete (GtkWidget *widget) {
  if (radio != NULL) {
    radio_stop_program();
  }
  _exit(0);
}

static int init(gpointer data) {
  char wisdom_directory[1025];
  char text[1024];
  t_print("%s\n", __func__);
  t_print("LC_ALL=%s\n", setlocale(LC_ALL, NULL));
  t_print("LC_NUMERIC=%s\n", setlocale(LC_NUMERIC, NULL));
  //
  // We want to intercept some key strokes
  //
  gtk_widget_add_events(top_window, GDK_KEY_PRESS_MASK);
  keypress_signal_id = g_signal_connect(top_window, "key_press_event", G_CALLBACK(discovery_keypress_cb), NULL);
  audio_get_cards();
  cursor_arrow = gdk_cursor_new(GDK_ARROW);
  cursor_watch = gdk_cursor_new(GDK_WATCH);
  gdk_window_set_cursor(gtk_widget_get_window(top_window), cursor_watch);
  //
  // Let WDSP (via FFTW) check for wisdom file in current dir
  // If there is one, the "wisdom thread" takes no time
  // Depending on the WDSP version, the file is wdspWisdom or wdspWisdom00.
  //
  (void) getcwd(text, sizeof(text));
  snprintf(wisdom_directory, sizeof(wisdom_directory), "%s/", text);
  t_print("%s: Securing wisdom file in directory: %s\n", __func__, wisdom_directory);
  status_text("Checking FFTW Wisdom file ...");
  wisdom_running = 1;
  pthread_create(&wisdom_thread_id, NULL, wisdom_thread, wisdom_directory);
  while (wisdom_running) {
    // wait for the wisdom thread to complete, meanwhile
    // handling any GTK events.
    usleep(100000); // 100ms
    while (gtk_events_pending ()) {
      gtk_main_iteration ();
    }
    snprintf(text, sizeof(text), "Do not close window until wisdom plans are completed ...\n\n... %s",
             wisdom_get_status());
    status_text(text);
  }
  //
  // If requested, try to quickly start in client mode
  // Get audio compression and reconnection options from props file first,
  // since we are by-passing the Discovery screen.
  // If no success after 15 seconds, give up and start "normal" Discovery
  //
  if (do_client) {
    loadProperties("remote.props");
    GetPropI0("audio_compression", audio_compression);
    GetPropI0("auto_reconnect", remote_auto_reconnect);
    for (int i = 0; i < 60; i++) {
      if (radio_connect_remote(client_host, client_port, client_pwd) == 0) { return 0; }
      usleep(250000);
    }
  }
  //
  // When widsom plans are complete, start discovery process
  //
  g_timeout_add(100, delayed_discovery, NULL);
  return 0;
}

static void activate_pihpsdr(GtkApplication *app, gpointer data) {
  GtkWidget *label;
  char text[256];
  t_print("%s: Build: %s (Commit: %s, Date: %s)\n", __func__, build_version, build_commit, build_date);
  t_print("%s: GTK+ version %u.%u.%u\n", __func__, gtk_major_version, gtk_minor_version, gtk_micro_version);
  uname(&unameData);
  t_print("%s: sysname=  %s\n", __func__, unameData.sysname);
  t_print("%s: nodename= %s\n", __func__, unameData.nodename);
  t_print("%s: release=  %s\n", __func__, unameData.release);
  t_print("%s: machine=  %s\n", __func__, unameData.machine);
  load_css();
  //
  // Start with default font. The selected
  // becomes active if the radio is started
  //
  load_font(0);
  GdkDisplay *display = gdk_display_get_default();
  if (display == NULL) {
    t_print("%s: FATAL: no default display!\n", __func__);
    _exit(0);
  }
  screen = gdk_display_get_default_screen(display);
  if (screen == NULL) {
    t_print("%s: FATAL: no default screen!\n", __func__);
    _exit(0);
  }
  //
  // Create top window with minimum size
  //
  top_window = gtk_application_window_new (app);
  gtk_widget_set_size_request(top_window, 100, 100);
  gtk_window_set_title (GTK_WINDOW (top_window), "piHPSDR");
  //
  // do not use GTK_WIN_POS_CENTER_ALWAYS, since this will let the
  // window jump back to the center each time the window is
  // re-created, e.g. in reconfigure_radio()
  //
  // Note: enabling "resizable" leads to strange behaviour in the
  //       Wayland window manager so we  suppress this. All resize
  //       events are "programmed" and not "user intervention"
  //       anyway.
  //
  gtk_window_set_position(GTK_WINDOW(top_window), GTK_WIN_POS_CENTER);
  gtk_window_set_resizable(GTK_WINDOW(top_window), FALSE);
  //
  // Get the position of the top window, and then determine
  // to which monitor this position belongs.
  //
  gint x, y;
  gtk_window_get_position(GTK_WINDOW(top_window), &x, &y);
  this_monitor = gdk_screen_get_monitor_at_point(screen, x, y);
  t_print("%s: Monitor Number within Screen=%d\n", __func__, this_monitor);
  //
  // Determine the size of "our" monitor
  //
  GdkRectangle rect;
  gdk_screen_get_monitor_geometry(screen, this_monitor, &rect);
  // Start with 832x500 (default size)
  // This is all overridden later for the radio from the props file
  display_width[0] = rect.width;
  display_height[0] = rect.height;
  display_width[1]  = 832;
  display_height[1] = 500;
  display_size   = 1;  // Custom
  t_print("%s: Monitor: width=%d height=%d\n", __func__, display_width[0], display_height[0]);
  //
  // Go to full-screen mode for screens smaller than 832x500
  //
  if (display_width[0] < 850 && display_height[0] < 500) {
    display_size = 0;   // FullScreen
  }
  t_print("%s: display_width=%d display_height=%d\n", __func__,
          display_width[display_size], display_height[display_size]);
  if (display_size == 0) {
    t_print("%s: Going full screen\n", __func__);
    gtk_window_fullscreen_on_monitor(GTK_WINDOW(top_window), screen, this_monitor);
  } else {
    t_print("%s: display_width=%d display_height=%d\n", __func__,
            display_width[display_size], display_height[display_size]);
  }
  g_signal_connect (top_window, "delete-event", G_CALLBACK (main_delete), NULL);
  topgrid = gtk_grid_new();
  gtk_widget_set_size_request(topgrid, display_width[display_size], display_height[display_size]);
  gtk_grid_set_row_homogeneous(GTK_GRID(topgrid), FALSE);
  gtk_grid_set_column_homogeneous(GTK_GRID(topgrid), FALSE);
  gtk_grid_set_column_spacing (GTK_GRID(topgrid), 10);
  gtk_container_add (GTK_CONTAINER (top_window), topgrid);
  //
  // Closely following Heiko's suggestion, we now have the HPSDR log contained
  // in the code and need not fiddle around with the question from where to load it.
  //
  GtkWidget *image = piHPSDR_logo();
  if (image) {
    gtk_grid_attach(GTK_GRID(topgrid), image, 0, 0, 1, 10);
    gtk_widget_set_valign(image, GTK_ALIGN_FILL | GTK_ALIGN_START);
  }
  int row = 0;
  label = gtk_label_new("piHPSDR V3");
  gtk_widget_set_halign(label, GTK_ALIGN_START);
  gtk_widget_set_name(label, "big_txt");
  gtk_grid_attach(GTK_GRID(topgrid), label, 1, row++, 4, 1);
  label = gtk_label_new("Originally written by John Melton (G0ORX/N6LYT)\n"
                        "Extended and maintained by Christoph van Wüllen (DL1YCF)");
  gtk_widget_set_name(label, "med_txt");
  gtk_widget_set_halign(label, GTK_ALIGN_START);
  gtk_grid_attach(GTK_GRID(topgrid), label, 1, row++, 1, 1);
  snprintf(text, sizeof(text), "Version %s (Commit: %s, Date: %s)\nOptions: %s\nAudio Module: %s",
           build_version, build_commit, build_date, build_options, build_audio);
  label = gtk_label_new(text);
  gtk_widget_set_name(label, "med_txt");
  gtk_widget_set_halign(label, GTK_ALIGN_START);
  gtk_grid_attach(GTK_GRID(topgrid), label, 1, row++, 1, 1);
  status_label = gtk_label_new(NULL);
  gtk_widget_set_name(status_label, "med_txt");
  gtk_widget_set_halign(status_label, GTK_ALIGN_START);
  gtk_grid_attach(GTK_GRID(topgrid), status_label, 1, row++, 1, 1);
  gtk_widget_show_all(top_window);
  g_idle_add(init, NULL);
}

#ifdef __APPLE__
static void check_ethernet_interfaces() {
  //
  // The sole purpose of this is to test MacOS TCC allowance
  // for "local network access" early on startup. So this is
  // only called on MacOS, and only interfaces that  are up
  // and running are tested, and loopback interfaces are skipped
  // (since they do not require "local network access" allowance).
  //
  // Upon failure, a diagnostic message is printed.
  //
  static struct sockaddr_in if_addr = {0};
  struct ifaddrs *addrs, *ifa;
  struct sockaddr_in to_addr = {0};
  unsigned char buffer[63];
  int sock, rc;
  if (getifaddrs(&addrs) != 0) {
    t_print("%s: getifaddr failed\n", __func__);
    return;
  }
  ifa = addrs;
  while (ifa && ifa->ifa_addr) {
    if (ifa->ifa_addr->sa_family != AF_INET || (ifa->ifa_flags & IFF_LOOPBACK) == IFF_LOOPBACK
          || (ifa->ifa_flags & IFF_UP) != IFF_UP || (ifa->ifa_flags & IFF_RUNNING) != IFF_RUNNING) {
       ifa = ifa->ifa_next;
       continue;
    }
    // try this interface
    t_print("%s: Testing %s\n", __func__, ifa->ifa_name);
    sock = socket(PF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
      t_perror("Cannot create socket for checking:");
      ifa = ifa->ifa_next;
      continue;
    }
    if (ifa->ifa_addr->sa_family == AF_INET) {
      memcpy(&if_addr, ifa->ifa_addr, sizeof(if_addr));
    }
    // bind to this interface and the discovery port
    if_addr.sin_family = AF_INET;
    if_addr.sin_port = htons(0);  // system assigned port
    if (bind(sock, (struct sockaddr *) &if_addr, sizeof(if_addr)) < 0) {
      t_perror("Bind socket failed for checking:");
      close(sock);
      ifa = ifa->ifa_next;
      continue;
    }
    int on = 1;
    rc = setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on));
    if (rc != 0) {
      t_perror("Cannot set SO_BROADCAST:");
      close(sock);
      ifa = ifa->ifa_next;
      continue;
    }
    to_addr.sin_family = AF_INET;
    to_addr.sin_port = htons(1024);
    to_addr.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    int optval = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &optval, sizeof(optval));
    setsockopt(sock, SOL_SOCKET, SO_REUSEPORT, &optval, sizeof(optval));
    memset(buffer, 0, 63);
    //
    // This is not a legal HPSDR packet, so piHPSDR will not get a response
    //
    buffer[0] = 0xAA;
    buffer[1] = 0xBB;
    buffer[2] = 0xCC;
    t_print("%s: Sending dummy packet\n", __func__);
    if (sendto(sock, buffer, 63, 0, (struct sockaddr *) &to_addr, sizeof(to_addr)) < 0) {
      //
      // On MacOS with "LocalNetworkAccess" not allowed, this results in a
      // "no route to host" error.
      //
      t_perror("CheckInterface: sendto socket failed for discovery_socket:");
      t_print("%s: Error sending test packet to Interface %s\n", __func__, ifa->ifa_name);
      t_print("%s: --> On MacOS, the reason for this could be that piHPSDR\n", __func__);
      t_print("%s: --> does not have 'Local Network' allowance.\n", __func__);
      t_print("%s: --> This can be changed in SystemSettings->Security\n", __func__);
    } else {
      t_print("%s: Dummy packet successfully sent to Interface %s\n", __func__, ifa->ifa_name);
    }
    usleep(100000);
    close(sock);
    ifa = ifa->ifa_next;
  }
}
#endif

int main(int argc, char **argv) {
  GtkApplication *pihpsdr;
  int rc;
  char name[1024];
  //
  // If invoked with -V, print version and FPGA firmware compatibility information
  //
  if (argc >= 2 && !strcmp("-V", argv[1])) {
    fprintf(stderr, "piHPSDR version %s(%s); built %s\n", build_version, build_commit, build_date);
    fprintf(stderr, "Compile-time options      : %sAudioModule=%s\n", build_options, build_audio);
    exit(0);
  }
  //
  // If invoked with -TestMenu, then set a flag for using the test menu
  // (debug and program development only)
  //
  if (argc >= 2 && !strcmp("-TestMenu", argv[1])) {
    open_test_menu = 1;
    for (int i = 2; i < argc; i++) { argv[i - 1] = argv[i]; }
    argc--;
  }
  snprintf(client_pgm, sizeof(client_pgm), "%s", argv[0]);
  if (argc >= 5 && !strcmp("-client", argv[1])) {
    do_client = 1;
    snprintf(client_host, sizeof(client_host), "%s", argv[2]);
    snprintf(client_pwd, sizeof(client_pwd), "%s", argv[4]);
    client_port = atoi(argv[3]);
    for (int i = 5; i < argc; i++) { argv[i - 4] = argv[i]; }
    argc -= 4;
    //
    // PARANOIA: if we come from an exexle(), file descriptors may
    //           still be open (BUT, this applies to many other things)
    //
    for (int i = 3; i < 99; i++) {
      shutdown(i, SHUT_RDWR);
      close(i);
    }
  }
  startup(argv[0]);
#ifdef __APPLE__
  //
  // This tries all interfaces and does no real work. However,
  // it might be useful to get TCC allowance for local network
  // access on Apple Macintosh
  //
  check_ethernet_interfaces();
#endif
  setlocale(LC_ALL, "C");  // make a decimal point a decimal point
  //
  // The following call will most likely fail (until this program
  // has the privileges to reduce the nice value). But if the
  // privilege is there, it may help to run piHPSDR at a lower nice
  // value.
  //
  rc = getpriority(PRIO_PROCESS, 0);
  t_print("%s: Base priority on startup: %d\n", __func__, rc);
  setpriority(PRIO_PROCESS, 0, -10);
  rc = getpriority(PRIO_PROCESS, 0);
  t_print("%s: Base priority after adjustment: %d\n", __func__, rc);
  snprintf(name, sizeof(name), "org.g0orx.pihpsdr.pid%d", getpid());
  gtk_disable_setlocale();  // keep having a decimal point as a decimal point
  pihpsdr = gtk_application_new(name, G_APPLICATION_FLAGS_NONE);
  g_signal_connect(pihpsdr, "activate", G_CALLBACK(activate_pihpsdr), NULL);
  rc = g_application_run(G_APPLICATION(pihpsdr), argc, argv);
  t_print("%s: exiting ...\n", __func__);
  g_object_unref(pihpsdr);
  return rc;
}

int fatal_error(gpointer data) {
  //
  // This replaces the calls to exit. It now emits
  // a GTK modal dialog waiting for user response.
  // After this response, the program exits.
  //
  // The red color chosen for the first string should
  // work both on the dark and light themes.
  //
  // Note this must only be called from the "main thread", that is,
  // you can only invoke this function via g_idle_add()
  //
  const gchar *msg = (gchar *) data;
  static int quit = 0;
  if (quit) {
    return G_SOURCE_REMOVE;
  }
  quit = 1;
  if (top_window) {
    GtkDialogFlags flags = GTK_DIALOG_DESTROY_WITH_PARENT;
    GtkWidget *dialog = gtk_message_dialog_new_with_markup (GTK_WINDOW(top_window),
      flags,
      GTK_MESSAGE_ERROR,
      GTK_BUTTONS_CLOSE,
      "<span color='red' size='x-large' weight='bold'>piHPSDR warning/error message:</span>"
      "\n\n<span size='x-large' weight='bold'>   %s</span>\n\n",
      msg);
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
  }
  if (!strncmp(msg, "FATAL", 5)) {
    exit(1);
  }
  quit = 0;
  return G_SOURCE_REMOVE;
}

//
// run_curl() runs a "curl" and returns the result in a buffer.
// The result may be stripped to fit but contains a trailing zero.
//
struct _curlbuf {
  char *buf;
  size_t len;
  size_t pos;
};

//cppcheck-suppress constParameterCallback
static size_t curl_cb(char *ptr, size_t size, size_t nmemb, void *data) {
  struct _curlbuf *result = (struct _curlbuf *) data;
  //
  // copy all into our result buffer until it is (nearly full)
  //
  if (result->len > size * nmemb + 1) { result->len = size * nmemb + 1; }
  while (result->pos < result->len - 1) { result->buf[result->pos++] = *ptr++; }
  //
  // Add a trailing zero, but this is overwritten when the next chunk comes
  //
  result->buf[result->pos] = 0;
  return size * nmemb;
}

int run_curl(const char *url, char*buf, size_t buflen, int time) {
  int ret;
  CURL *curl_handle = curl_easy_init();
  struct _curlbuf curlbuf;
  curlbuf.buf = buf;
  curlbuf.len = buflen;
  curlbuf.pos = 0;
  *buf = 0;
  if (!curl_handle) { return -1; }
  ret = 0;
  curl_easy_setopt(curl_handle, CURLOPT_URL, url);
  curl_easy_setopt(curl_handle, CURLOPT_TIMEOUT, (long) time);
  curl_easy_setopt(curl_handle, CURLOPT_WRITEDATA, &curlbuf);
  curl_easy_setopt(curl_handle, CURLOPT_WRITEFUNCTION, curl_cb);
  CURLcode cerr = curl_easy_perform(curl_handle);
  if (cerr  != CURLE_OK) {
    t_print("%s: %s\n", __func__, curl_easy_strerror(cerr));
    ret = -1;
  }
  curl_easy_cleanup(curl_handle);
  return ret;
}
