#include "system_info.h"
#include "encoder.h"

#include <string.h>

/* The encoder module is deliberately thin: it selects the encoder element,
 * applies tuning properties and provides the caps string. */

static void
set_if_exists (GstElement *el, const char *prop, const char *value)
{
  if (g_object_class_find_property (G_OBJECT_GET_CLASS (el), prop))
    g_object_set (el, prop, value, NULL);
}

static void
set_uint_if_exists (GstElement *el, const char *prop, guint value)
{
  if (g_object_class_find_property (G_OBJECT_GET_CLASS (el), prop))
    g_object_set (el, prop, value, NULL);
}

gboolean
sl_encoder_configure (GstElement *enc, const SlEncoderInfo *info, int bitrate_kbps, int fps)
{
  if (!enc || !info)
    return FALSE;

  guint gop = (guint) fps * 2;

  if (strcmp (info->element, "nvh264enc") == 0) {
    set_if_exists (enc, "preset", "p4");
    set_if_exists (enc, "rc-mode", "cbr");
    set_uint_if_exists (enc, "bitrate", (guint) bitrate_kbps);
    set_uint_if_exists (enc, "max-bitrate", (guint) bitrate_kbps);
    g_object_set (enc, "gop-size", (gint) gop, NULL);
  } else if (strcmp (info->element, "qsvh264enc") == 0) {
    set_if_exists (enc, "rate-control", "cbr");
    set_uint_if_exists (enc, "bitrate", (guint) bitrate_kbps);
    set_uint_if_exists (enc, "gop-size", gop);
    g_object_set (enc, "low-latency", TRUE, "b-frames", 0, NULL);
  } else if (strcmp (info->element, "vah264enc") == 0) {
    g_object_set (enc, "rate-control", 2 /* cbr */, "bitrate", (guint) bitrate_kbps,
                  "key-int-max", gop, "b-frames", 0u, "target-usage", 4u, NULL);
  } else if (strcmp (info->element, "vah264lpenc") == 0) {
    g_object_set (enc, "bitrate", (guint) bitrate_kbps, "key-int-max", gop,
                  "b-frames", 0u, "target-usage", 4u, NULL);
  } else if (strcmp (info->element, "x264enc") == 0) {
    g_object_set (enc, "bitrate", (guint) bitrate_kbps, "speed-preset", 3 /* veryfast */,
                  "tune", 0x4 /* zerolatency */, "key-int-max", gop,
                  "rc-lookahead", 0, "bframes", 0, "threads", 0, NULL);
    if (g_object_class_find_property (G_OBJECT_GET_CLASS (enc), "byte-stream"))
      g_object_set (enc, "byte-stream", TRUE, NULL);
  } else {
    return FALSE;
  }

  return TRUE;
}
