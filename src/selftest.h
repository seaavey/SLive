#pragma once

#include <gio/gio.h>
#include <glib.h>
#include <gst/gst.h>

/* Headless local test recording: uses the same SlEngine pipeline as the GUI
 * "Tes lokal" button (test pattern + tone, H.264 + AAC into FLV).
 * Returns 0 on success (bytes were written), 1 otherwise. */
typedef struct {
  const char *output;
  int seconds;
  int width;
  int height;
  int fps;
  int bitrate_kbps;
  const char *encoder_id;
  gboolean quiet;
} SlSelfTestOptions;

int sl_selftest_run (const SlSelfTestOptions *options);
