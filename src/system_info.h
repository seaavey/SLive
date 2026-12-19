#pragma once

#include <gio/gio.h>
#include <glib.h>
#include <gst/gst.h>

typedef enum {
  SL_ENCODER_KIND_HW = 0,
  SL_ENCODER_KIND_SW,
} SlEncoderKind;

typedef struct {
  const char *id;
  const char *element;
  const char *label;
  SlEncoderKind kind;
} SlEncoderInfo;

typedef struct {
  gboolean gst_ready;
  char *gst_version;
  GPtrArray *encoders; /* SlEncoderInfo*, owned */
  guint cpu_count;
} SlSystemInfo;

SlSystemInfo *sl_system_info_new (void);
void sl_system_info_free (SlSystemInfo *info);

gboolean sl_gst_init (GError **error);

const SlEncoderInfo *sl_system_info_encoder_by_id (SlSystemInfo *info, const char *id);
const SlEncoderInfo *sl_system_info_pick_encoder (SlSystemInfo *info, const char *preferred_id);
const SlEncoderInfo *sl_system_info_next_fallback (SlSystemInfo *info, const SlEncoderInfo *current);

/* True when the encoder really produces a frame on this machine. */
gboolean sl_encoder_probe (const SlEncoderInfo *encoder, GError **error);

const char *sl_aac_encoder_element (void);

double sl_process_cpu_percent (void);
gint64 sl_process_rss_kb (void);
gint64 sl_system_total_ram_kb (void);
