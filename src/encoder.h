#pragma once

#include <glib.h>
#include <gst/gst.h>

#include "system_info.h"

/* Apply bitrate/GOP/latency tuning for the selected encoder. */
gboolean sl_encoder_configure (GstElement *enc, const SlEncoderInfo *info,
                               int bitrate_kbps, int fps);
