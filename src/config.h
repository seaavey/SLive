#pragma once

#include <glib.h>

typedef enum {
  SL_SOURCE_SCREEN = 0,
  SL_SOURCE_WINDOW,
  SL_SOURCE_WEBCAM,
  SL_SOURCE_TEST,
} SlSourceType;

typedef struct {
  char *rtmp_url;
  SlSourceType source;
  char *window_xid;
  char *webcam_device;
  int webcam_width;
  int webcam_height;
  int webcam_fps;
  gboolean webcam_mjpeg;
  char *mic_device;
  double mic_volume;
  gboolean mic_mute;
  char *desktop_device;
  double desktop_volume;
  gboolean desktop_mute;
  int width;
  int height;
  int fps;
  int bitrate_kbps;
  gboolean preview_enabled;
  gboolean fit_crop;
} SlConfig;

SlConfig *sl_config_new (void);
void sl_config_free (SlConfig *cfg);

gboolean sl_config_load (SlConfig *cfg, const char *path, GError **error);
gboolean sl_config_save (const SlConfig *cfg, const char *path, GError **error);
char *sl_config_default_path (void);

/* Validation helpers. All error strings are Indonesian, caller frees. */
gboolean sl_rtmp_url_valid (const char *url, char **error_msg);
char *sl_rtmp_normalize_url (const char *url);
gboolean sl_stream_key_valid (const char *key, char **error_msg);
char *sl_build_location (const char *url, const char *key);

/* Secret hygiene */
char *sl_mask_secret (const char *secret);
char *sl_redact_text (const char *text, const char *secret);

int sl_recommended_bitrate (int width, int height, int fps);
const char *sl_source_type_name (SlSourceType type);
SlSourceType sl_source_type_from_name (const char *name);
