#include "config.h"

#include <errno.h>
#include <string.h>
#include <stdio.h>

#include <glib/gstdio.h>

#define GROUP_SETTINGS "settings"
#define GROUP_VIDEO "video"
#define GROUP_AUDIO "audio"
#define GROUP_CAPTURE "capture"

SlConfig *
sl_config_new (void)
{
  SlConfig *cfg = g_new0 (SlConfig, 1);

  cfg->rtmp_url = g_strdup ("");
  cfg->source = SL_SOURCE_WEBCAM;
  cfg->window_xid = g_strdup ("");
  cfg->webcam_device = g_strdup ("/dev/video0");
  cfg->webcam_width = 1280;
  cfg->webcam_height = 720;
  cfg->webcam_fps = 30;
  cfg->webcam_mjpeg = TRUE;
  cfg->mic_device = g_strdup ("");
  cfg->mic_volume = 1.0;
  cfg->mic_mute = FALSE;
  cfg->desktop_device = g_strdup ("");
  cfg->desktop_volume = 0.6;
  cfg->desktop_mute = TRUE;
  cfg->width = 720;
  cfg->height = 1280;
  cfg->fps = 30;
  cfg->bitrate_kbps = 2500;
  cfg->preview_enabled = TRUE;
  cfg->fit_crop = FALSE;

  return cfg;
}

void
sl_config_free (SlConfig *cfg)
{
  if (!cfg)
    return;
  g_free (cfg->rtmp_url);
  g_free (cfg->window_xid);
  g_free (cfg->webcam_device);
  g_free (cfg->mic_device);
  g_free (cfg->desktop_device);
  g_free (cfg);
}

char *
sl_config_default_path (void)
{
  return g_build_filename (g_get_user_config_dir (), "seaavey-live", "config.ini", NULL);
}

static double
clamp_double (double value, double lo, double hi)
{
  if (value < lo)
    return lo;
  if (value > hi)
    return hi;
  return value;
}

static int
read_int (GKeyFile *kf, const char *group, const char *key, int fallback, int lo, int hi)
{
  g_autoptr (GError) error = NULL;
  int value = g_key_file_get_integer (kf, group, key, &error);

  if (error)
    return fallback;
  if (value < lo)
    return lo;
  if (value > hi)
    return hi;

  return value;
}

static gboolean
read_bool (GKeyFile *kf, const char *group, const char *key, gboolean fallback)
{
  g_autoptr (GError) error = NULL;
  gboolean value = g_key_file_get_boolean (kf, group, key, &error);

  return error ? fallback : value;
}

static double
read_double (GKeyFile *kf, const char *group, const char *key, double fallback, double lo, double hi)
{
  g_autoptr (GError) error = NULL;
  double value = g_key_file_get_double (kf, group, key, &error);

  return error ? fallback : clamp_double (value, lo, hi);
}

static char *
read_string (GKeyFile *kf, const char *group, const char *key, const char *fallback)
{
  char *value = g_key_file_get_string (kf, group, key, NULL);

  if (!value)
    return g_strdup (fallback);
  if (!g_utf8_validate (value, -1, NULL)) {
    g_free (value);
    return g_strdup (fallback);
  }

  return value;
}

gboolean
sl_config_load (SlConfig *cfg, const char *path, GError **error)
{
  g_autoptr (GKeyFile) kf = g_key_file_new ();
  g_autofree char *source_name = NULL;
  char *value;

  g_return_val_if_fail (cfg != NULL, FALSE);
  g_return_val_if_fail (path != NULL, FALSE);

  if (!g_key_file_load_from_file (kf, path, G_KEY_FILE_NONE, error))
    return FALSE;

  value = read_string (kf, GROUP_SETTINGS, "rtmp_url", "");
  g_free (cfg->rtmp_url);
  cfg->rtmp_url = value;

  source_name = read_string (kf, GROUP_CAPTURE, "source", "webcam");
  cfg->source = sl_source_type_from_name (source_name);
  if (cfg->source == SL_SOURCE_TEST && strcmp (source_name, "test") != 0)
    cfg->source = SL_SOURCE_WEBCAM;

  g_free (cfg->window_xid);
  cfg->window_xid = read_string (kf, GROUP_CAPTURE, "window_xid", "");

  value = read_string (kf, GROUP_CAPTURE, "webcam_device", "/dev/video0");
  g_free (cfg->webcam_device);
  cfg->webcam_device = value;
  cfg->webcam_width = read_int (kf, GROUP_CAPTURE, "webcam_width", 1280, 160, 4096);
  cfg->webcam_height = read_int (kf, GROUP_CAPTURE, "webcam_height", 720, 120, 2160);
  cfg->webcam_fps = read_int (kf, GROUP_CAPTURE, "webcam_fps", 30, 5, 60);
  cfg->webcam_mjpeg = read_bool (kf, GROUP_CAPTURE, "webcam_mjpeg", TRUE);

  value = read_string (kf, GROUP_AUDIO, "mic_device", "");
  g_free (cfg->mic_device);
  cfg->mic_device = value;
  cfg->mic_volume = read_double (kf, GROUP_AUDIO, "mic_volume", 1.0, 0.0, 2.0);
  cfg->mic_mute = read_bool (kf, GROUP_AUDIO, "mic_mute", FALSE);

  value = read_string (kf, GROUP_AUDIO, "desktop_device", "");
  g_free (cfg->desktop_device);
  cfg->desktop_device = value;
  cfg->desktop_volume = read_double (kf, GROUP_AUDIO, "desktop_volume", 0.6, 0.0, 2.0);
  cfg->desktop_mute = read_bool (kf, GROUP_AUDIO, "desktop_mute", TRUE);

  cfg->width = read_int (kf, GROUP_VIDEO, "width", 720, 360, 2160);
  cfg->height = read_int (kf, GROUP_VIDEO, "height", 1280, 640, 3840);
  cfg->fps = read_int (kf, GROUP_VIDEO, "fps", 30, 10, 60);
  if (cfg->fps != 25 && cfg->fps != 30 && cfg->fps != 60)
    cfg->fps = 30;
  cfg->bitrate_kbps = read_int (kf, GROUP_VIDEO, "bitrate_kbps", 2500, 500, 12000);
  cfg->preview_enabled = read_bool (kf, GROUP_VIDEO, "preview_enabled", TRUE);
  cfg->fit_crop = read_bool (kf, GROUP_VIDEO, "fit_crop", FALSE);

  return TRUE;
}

gboolean
sl_config_save (const SlConfig *cfg, const char *path, GError **error)
{
  g_autoptr (GKeyFile) kf = g_key_file_new ();
  g_autofree char *dir = NULL;
  g_autofree char *data = NULL;
  gsize len = 0;

  g_return_val_if_fail (cfg != NULL, FALSE);
  g_return_val_if_fail (path != NULL, FALSE);

  /* The stream key is intentionally never written. */
  g_key_file_set_string (kf, GROUP_SETTINGS, "rtmp_url", cfg->rtmp_url ? cfg->rtmp_url : "");

  g_key_file_set_string (kf, GROUP_CAPTURE, "source", sl_source_type_name (cfg->source));
  g_key_file_set_string (kf, GROUP_CAPTURE, "window_xid", cfg->window_xid ? cfg->window_xid : "");
  g_key_file_set_string (kf, GROUP_CAPTURE, "webcam_device",
                         cfg->webcam_device ? cfg->webcam_device : "/dev/video0");
  g_key_file_set_integer (kf, GROUP_CAPTURE, "webcam_width", cfg->webcam_width);
  g_key_file_set_integer (kf, GROUP_CAPTURE, "webcam_height", cfg->webcam_height);
  g_key_file_set_integer (kf, GROUP_CAPTURE, "webcam_fps", cfg->webcam_fps);
  g_key_file_set_boolean (kf, GROUP_CAPTURE, "webcam_mjpeg", cfg->webcam_mjpeg);

  g_key_file_set_string (kf, GROUP_AUDIO, "mic_device", cfg->mic_device ? cfg->mic_device : "");
  g_key_file_set_double (kf, GROUP_AUDIO, "mic_volume", cfg->mic_volume);
  g_key_file_set_boolean (kf, GROUP_AUDIO, "mic_mute", cfg->mic_mute);
  g_key_file_set_string (kf, GROUP_AUDIO, "desktop_device", cfg->desktop_device ? cfg->desktop_device : "");
  g_key_file_set_double (kf, GROUP_AUDIO, "desktop_volume", cfg->desktop_volume);
  g_key_file_set_boolean (kf, GROUP_AUDIO, "desktop_mute", cfg->desktop_mute);

  g_key_file_set_integer (kf, GROUP_VIDEO, "width", cfg->width);
  g_key_file_set_integer (kf, GROUP_VIDEO, "height", cfg->height);
  g_key_file_set_integer (kf, GROUP_VIDEO, "fps", cfg->fps);
  g_key_file_set_integer (kf, GROUP_VIDEO, "bitrate_kbps", cfg->bitrate_kbps);
  g_key_file_set_boolean (kf, GROUP_VIDEO, "preview_enabled", cfg->preview_enabled);
  g_key_file_set_boolean (kf, GROUP_VIDEO, "fit_crop", cfg->fit_crop);

  dir = g_path_get_dirname (path);
  if (g_mkdir_with_parents (dir, 0700) != 0) {
    int saved_errno = errno;
    g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved_errno),
                 "Tidak dapat membuat direktori konfigurasi: %s", g_strerror (saved_errno));
    return FALSE;
  }

  data = g_key_file_to_data (kf, &len, NULL);
  if (!g_file_set_contents (path, data, (gssize) len, error))
    return FALSE;

  (void) g_chmod (path, 0600);
  return TRUE;
}

/* --- Validation ------------------------------------------------------- */

static gboolean
is_host_char (char c)
{
  return g_ascii_isalnum (c) || c == '.' || c == '-' || c == '_';
}

char *
sl_rtmp_normalize_url (const char *url)
{
  g_autofree char *trimmed = NULL;
  const char *p;
  gboolean has_scheme = FALSE;

  if (!url)
    return NULL;

  trimmed = g_strdup (url);
  g_strstrip (trimmed);
  if (!*trimmed)
    return NULL;

  has_scheme = g_str_has_prefix (trimmed, "rtmp://") || g_str_has_prefix (trimmed, "rtmps://");
  if (has_scheme)
    return g_strdup (trimmed);

  if (strstr (trimmed, "://"))
    return NULL;

  p = trimmed;
  while (*p) {
    if (*p == '/' || *p == ':')
      break;
    if (!is_host_char (*p))
      return NULL;
    p++;
  }
  if (p == trimmed)
    return NULL;

  return g_strconcat ("rtmp://", trimmed, NULL);
}

gboolean
sl_rtmp_url_valid (const char *url, char **error_msg)
{
  g_autofree char *normalized = NULL;
  const char *scheme_end, *host_start, *host_end, *path;
  const char *colon;
  g_autofree char *host = NULL;
  long port = 0;

  if (error_msg)
    *error_msg = NULL;

  if (!url || !*url) {
    if (error_msg)
      *error_msg = g_strdup ("URL server RTMP wajib diisi");
    return FALSE;
  }

  normalized = sl_rtmp_normalize_url (url);
  if (!normalized) {
    if (error_msg)
      *error_msg = g_strdup ("URL harus diawali rtmp:// atau rtmps://");
    return FALSE;
  }

  scheme_end = strstr (normalized, "://");
  host_start = scheme_end + 3;

  if (*host_start == '\0' || *host_start == '/') {
    if (error_msg)
      *error_msg = g_strdup ("URL tidak memiliki host");
    return FALSE;
  }

  host_end = host_start;
  while (*host_end && *host_end != '/' && *host_end != ':' && *host_end != '?' && *host_end != '#')
    host_end++;

  host = g_strndup (host_start, (gsize) (host_end - host_start));
  if (!*host) {
    if (error_msg)
      *error_msg = g_strdup ("URL tidak memiliki host");
    return FALSE;
  }
  for (const char *c = host; *c; c++) {
    if (!is_host_char (*c)) {
      if (error_msg)
        *error_msg = g_strdup ("Host pada URL mengandung karakter yang tidak valid");
      return FALSE;
    }
  }
  if (strstr (host, "..") || host[0] == '.' || host[0] == '-') {
    if (error_msg)
      *error_msg = g_strdup ("Host pada URL tidak valid");
    return FALSE;
  }

  colon = host_end;
  if (*colon == ':') {
    const char *digit = colon + 1;
    int digits = 0;

    while (g_ascii_isdigit (*digit)) {
      port = port * 10 + (*digit - '0');
      digit++;
      digits++;
      if (port > 65535) {
        if (error_msg)
          *error_msg = g_strdup ("Port pada URL tidak valid");
        return FALSE;
      }
    }
    if (digits == 0 || (*digit != '\0' && *digit != '/' && *digit != '?' && *digit != '#')) {
      if (error_msg)
        *error_msg = g_strdup ("Port pada URL tidak valid");
      return FALSE;
    }
    if (port < 1) {
      if (error_msg)
        *error_msg = g_strdup ("Port pada URL tidak valid");
      return FALSE;
    }
    host_end = digit;
  }

  path = host_end;
  if (*path != '/' || path[1] == '\0') {
    if (error_msg)
      *error_msg = g_strdup ("URL harus memiliki path, contoh rtmp://host/live");
    return FALSE;
  }

  for (const char *c = normalized; *c; c++) {
    if (g_ascii_isspace (*c) || (unsigned char) *c < 0x20) {
      if (error_msg)
        *error_msg = g_strdup ("URL mengandung karakter spasi atau kontrol");
      return FALSE;
    }
  }

  return TRUE;
}

gboolean
sl_stream_key_valid (const char *key, char **error_msg)
{
  size_t len;
  size_t nonspace = 0;

  if (error_msg)
    *error_msg = NULL;

  if (!key || !*key) {
    if (error_msg)
      *error_msg = g_strdup ("Stream key wajib diisi");
    return FALSE;
  }

  len = strlen (key);
  if (len > 512) {
    if (error_msg)
      *error_msg = g_strdup ("Stream key terlalu panjang");
    return FALSE;
  }

  for (const char *c = key; *c; c++) {
    unsigned char u = (unsigned char) *c;
    if (g_ascii_isspace (*c) || u < 0x20 || u == 0x7f) {
      if (error_msg)
        *error_msg = g_strdup ("Stream key mengandung spasi atau karakter kontrol");
      return FALSE;
    }
    if (!g_ascii_isalnum (*c) && *c != '-' && *c != '_' && *c != '.' && *c != '+') {
      if (error_msg)
        *error_msg = g_strdup ("Stream key mengandung karakter yang tidak valid");
      return FALSE;
    }
    nonspace++;
  }

  if (nonspace < 4) {
    if (error_msg)
      *error_msg = g_strdup ("Stream key terlalu pendek");
    return FALSE;
  }

  return TRUE;
}

char *
sl_build_location (const char *url, const char *key)
{
  g_autofree char *normalized = NULL;
  g_autofree char *trimmed_key = NULL;
  size_t len;

  if (!url || !key)
    return NULL;

  g_autofree char *u = g_strstrip (g_strdup (url));
  normalized = sl_rtmp_normalize_url (u);
  if (!normalized)
    return NULL;

  trimmed_key = g_strstrip (g_strdup (key));
  if (!*trimmed_key)
    return g_strdup (normalized);

  len = strlen (normalized);
  if (normalized[len - 1] == '/')
    return g_strconcat (normalized, trimmed_key, NULL);

  return g_strconcat (normalized, "/", trimmed_key, NULL);
}

char *
sl_mask_secret (const char *secret)
{
  size_t len;
  size_t visible;

  if (!secret || !*secret)
    return g_strdup ("(kosong)");

  len = strlen (secret);
  visible = len > 8 ? 4 : 0;

  if (visible == 0)
    return g_strdup ("********");

  return g_strdup_printf ("%.*s********", (int) visible, secret);
}

char *
sl_redact_text (const char *text, const char *secret)
{
  g_autofree char *masked = NULL;

  if (!text)
    return NULL;
  if (!secret || !*secret)
    return g_strdup (text);

  masked = sl_mask_secret (secret);
  {
    GString *out = g_string_new (NULL);
    const char *cursor = text;
    const char *match;

    while ((match = strstr (cursor, secret)) != NULL) {
      g_string_append_len (out, cursor, (gssize) (match - cursor));
      g_string_append (out, masked);
      cursor = match + strlen (secret);
    }
    g_string_append (out, cursor);
    return g_string_free (out, FALSE);
  }
}

int
sl_recommended_bitrate (int width, int height, int fps)
{
  gint64 pixels = (gint64) width * (gint64) height;
  double base;

  /* 720x1280@30 -> 2500 kbps, 1080x1920@30 -> 4000 kbps. */
  if (pixels <= 800 * 1400)
    base = 2500.0;
  else if (pixels <= 1150 * 2000)
    base = 4000.0;
  else
    base = 6000.0;

  if (fps >= 60)
    base *= 1.5;
  else if (fps <= 25)
    base *= 0.85;

  int result = (int) (base + 0.5);
  result = (result / 100) * 100;
  if (result < 500)
    result = 500;
  if (result > 12000)
    result = 12000;

  return result;
}

const char *
sl_source_type_name (SlSourceType type)
{
  switch (type) {
  case SL_SOURCE_SCREEN:
    return "screen";
  case SL_SOURCE_WINDOW:
    return "window";
  case SL_SOURCE_WEBCAM:
    return "webcam";
  case SL_SOURCE_TEST:
    return "test";
  }
  return "webcam";
}

SlSourceType
sl_source_type_from_name (const char *name)
{
  if (!name)
    return SL_SOURCE_WEBCAM;
  if (strcmp (name, "screen") == 0)
    return SL_SOURCE_SCREEN;
  if (strcmp (name, "window") == 0)
    return SL_SOURCE_WINDOW;
  if (strcmp (name, "test") == 0)
    return SL_SOURCE_TEST;
  return SL_SOURCE_WEBCAM;
}
