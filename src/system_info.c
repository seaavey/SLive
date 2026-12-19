#include "system_info.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const SlEncoderInfo k_encoder_defs[] = {
  {"nvenc", "nvh264enc", "NVIDIA NVENC", SL_ENCODER_KIND_HW},
  {"qsv", "qsvh264enc", "Intel Quick Sync (QSV)", SL_ENCODER_KIND_HW},
  {"vaapi", "vah264enc", "VA-API", SL_ENCODER_KIND_HW},
  {"vaapi-lp", "vah264lpenc", "VA-API Low Power", SL_ENCODER_KIND_HW},
  {"x264", "x264enc", "x264 (software)", SL_ENCODER_KIND_SW},
};

gboolean
sl_gst_init (GError **error)
{
  GError *err = NULL;

  if (gst_is_initialized ())
    return TRUE;
  if (!gst_init_check (NULL, NULL, &err)) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                 "GStreamer gagal diinisialisasi: %s",
                 err && err->message ? err->message : "kesalahan tidak diketahui");
    g_clear_error (&err);
    return FALSE;
  }

  return TRUE;
}

static gboolean
element_available (const char *name)
{
  GstElementFactory *factory = gst_element_factory_find (name);

  if (!factory)
    return FALSE;
  gst_object_unref (factory);
  return TRUE;
}

SlSystemInfo *
sl_system_info_new (void)
{
  SlSystemInfo *info = g_new0 (SlSystemInfo, 1);
  g_autoptr (GError) error = NULL;

  info->cpu_count = g_get_num_processors ();
  info->encoders = g_ptr_array_new_with_free_func (g_free);

  info->gst_ready = sl_gst_init (&error);
  if (!info->gst_ready) {
    g_warning ("%s", error ? error->message : "GStreamer init gagal");
    return info;
  }

  guint maj = 0, min = 0, micro = 0, nano = 0;
  gst_version (&maj, &min, &micro, &nano);
  info->gst_version = g_strdup_printf ("%u.%u.%u", maj, min, micro);

  for (gsize i = 0; i < G_N_ELEMENTS (k_encoder_defs); i++) {
    if (!element_available (k_encoder_defs[i].element))
      continue;
    SlEncoderInfo *copy = g_new0 (SlEncoderInfo, 1);
    *copy = k_encoder_defs[i];
    g_ptr_array_add (info->encoders, copy);
  }

  return info;
}

void
sl_system_info_free (SlSystemInfo *info)
{
  if (!info)
    return;
  g_ptr_array_free (info->encoders, TRUE);
  g_free (info->gst_version);
  g_free (info);
}

const SlEncoderInfo *
sl_system_info_encoder_by_id (SlSystemInfo *info, const char *id)
{
  if (!info || !id || !*id)
    return NULL;
  for (guint i = 0; i < info->encoders->len; i++) {
    const SlEncoderInfo *enc = g_ptr_array_index (info->encoders, i);
    if (strcmp (enc->id, id) == 0)
      return enc;
  }
  return NULL;
}

const SlEncoderInfo *
sl_system_info_pick_encoder (SlSystemInfo *info, const char *preferred_id)
{
  const SlEncoderInfo *preferred;
  const SlEncoderInfo *first_hw = NULL;

  if (!info || info->encoders->len == 0)
    return NULL;

  preferred = sl_system_info_encoder_by_id (info, preferred_id);
  if (preferred)
    return preferred;

  for (guint i = 0; i < info->encoders->len; i++) {
    const SlEncoderInfo *enc = g_ptr_array_index (info->encoders, i);
    if (enc->kind == SL_ENCODER_KIND_HW) {
      first_hw = enc;
      break;
    }
  }
  if (first_hw)
    return first_hw;

  for (guint i = 0; i < info->encoders->len; i++) {
    const SlEncoderInfo *enc = g_ptr_array_index (info->encoders, i);
    if (enc->kind == SL_ENCODER_KIND_SW)
      return enc;
  }

  return NULL;
}

const SlEncoderInfo *
sl_system_info_next_fallback (SlSystemInfo *info, const SlEncoderInfo *current)
{
  gboolean found = FALSE;

  if (!info || info->encoders->len == 0)
    return NULL;

  /* hardware first (in declared order), then software */
  for (int pass = 0; pass < 2; pass++) {
    SlEncoderKind want = pass == 0 ? SL_ENCODER_KIND_HW : SL_ENCODER_KIND_SW;

    for (guint i = 0; i < info->encoders->len; i++) {
      const SlEncoderInfo *enc = g_ptr_array_index (info->encoders, i);
      if (enc->kind != want)
        continue;
      if (found && enc != current)
        return enc;
      if (enc == current)
        found = TRUE;
    }
  }

  return NULL;
}

gboolean
sl_encoder_probe (const SlEncoderInfo *encoder, GError **error)
{
  g_autoptr (GError) gst_error = NULL;
  GstElement *pipeline;
  GstElement *encoder_el;
  GstElement *sink;
  GstBus *bus;
  GstMessage *msg;
  GstStateChangeReturn ret;
  gboolean ok = FALSE;

  if (error)
    *error = NULL;

  if (!encoder) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Encoder tidak diketahui");
    return FALSE;
  }

  if (!sl_gst_init (&gst_error)) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", gst_error->message);
    return FALSE;
  }

  pipeline = gst_pipeline_new ("probe");
  encoder_el = gst_element_factory_make (encoder->element, "enc");
  sink = gst_element_factory_make ("fakesink", "sink");

  if (!encoder_el || !sink) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                 "Elemen GStreamer '%s' tidak ditemukan", encoder->element);
    goto out;
  }

  g_object_set (encoder_el, "bitrate", 2000, NULL);
  g_object_set (sink, "sync", FALSE, NULL);

  if (!gst_bin_add (GST_BIN (pipeline), encoder_el) ||
      !gst_bin_add (GST_BIN (pipeline), sink)) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal merakit pipeline uji encoder");
    goto out;
  }

  {
    GstCaps *caps = gst_caps_from_string (
        "video/x-raw,format=NV12,width=360,height=640,framerate=30/1");
    GstElement *src = gst_element_factory_make ("videotestsrc", "src");
    GstElement *filter = gst_element_factory_make ("capsfilter", "caps");

    if (!src || !filter) {
      gst_caps_unref (caps);
      if (src)
        gst_object_unref (src);
      if (filter)
        gst_object_unref (filter);
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Elemen uji tidak tersedia");
      goto out;
    }
    g_object_set (src, "num-buffers", 5, "is-live", FALSE, NULL);
    g_object_set (filter, "caps", caps, NULL);
    gst_caps_unref (caps);

    if (!gst_bin_add (GST_BIN (pipeline), src) || !gst_bin_add (GST_BIN (pipeline), filter)) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal merakit pipeline uji encoder");
      goto out;
    }
    if (!gst_element_link_many (src, filter, encoder_el, sink, NULL)) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   "Encoder %s tidak dapat menangani format video", encoder->label);
      goto out;
    }
  }

  ret = gst_element_set_state (pipeline, GST_STATE_PLAYING);
  if (ret == GST_STATE_CHANGE_FAILURE) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Encoder %s gagal dimulai", encoder->label);
    goto out;
  }

  bus = gst_element_get_bus (pipeline);
  msg = gst_bus_timed_pop_filtered (bus, 3 * GST_SECOND,
                                    GST_MESSAGE_ERROR | GST_MESSAGE_EOS);
  if (msg) {
    if (GST_MESSAGE_TYPE (msg) == GST_MESSAGE_EOS) {
      ok = TRUE;
    } else {
      GError *err = NULL;
      gchar *debug = NULL;
      gst_message_parse_error (msg, &err, &debug);
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Encoder %s gagal: %s",
                   encoder->label, err && err->message ? err->message : "kesalahan tidak diketahui");
      g_clear_error (&err);
      g_free (debug);
    }
    gst_message_unref (msg);
  } else {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT,
                 "Encoder %s tidak menghasilkan frame dalam batas waktu", encoder->label);
  }
  gst_object_unref (bus);

out:
  if (pipeline) {
    gst_element_set_state (pipeline, GST_STATE_NULL);
    gst_object_unref (pipeline);
  }
  return ok;
}

const char *
sl_aac_encoder_element (void)
{
  GstElementFactory *factory = gst_element_factory_find ("fdkaacenc");

  if (factory) {
    gst_object_unref (factory);
    return "fdkaacenc";
  }
  factory = gst_element_factory_find ("avenc_aac");
  if (factory) {
    gst_object_unref (factory);
    return "avenc_aac";
  }
  return NULL;
}

/* --- process accounting ---------------------------------------------- */

static guint64
read_proc_stat_ticks (guint64 *start_time)
{
  g_autofree char *contents = NULL;
  char *paren;
  char *cursor;
  guint64 ticks = 0;
  guint field = 0;
  gint64 start = 0;

  if (!g_file_get_contents ("/proc/self/stat", &contents, NULL, NULL))
    return 0;

  paren = strrchr (contents, ')');
  if (!paren)
    return 0;
  cursor = paren + 2;

  /* field 3 is state, utime=14, stime=15, starttime=22 */
  field = 3;
  while (*cursor) {
    char *end = NULL;
    guint64 value;

    if (field == 22) {
      start = g_ascii_strtoll (cursor, &end, 10);
      if (start_time)
        *start_time = (guint64) start;
      break;
    }
    value = g_ascii_strtoull (cursor, &end, 10);
    if (end == cursor)
      break;
    if (field == 14 || field == 15)
      ticks += value;
    field++;
    cursor = end;
    while (*cursor == ' ')
      cursor++;
  }

  return ticks;
}

double
sl_process_cpu_percent (void)
{
  static guint64 last_ticks = 0;
  static gint64 last_usec = 0;
  static gboolean initialized = FALSE;
  guint64 ticks = read_proc_stat_ticks (NULL);
  gint64 now = g_get_monotonic_time ();
  long hz = sysconf (_SC_CLK_TCK);
  double percent = 0.0;

  if (hz <= 0)
    hz = 100;

  if (initialized && now > last_usec) {
    double elapsed = (double) (now - last_usec) / 1e6;
    double cpu_seconds = (double) (ticks - last_ticks) / (double) hz;
    percent = (cpu_seconds / elapsed) * 100.0;
  }

  last_ticks = ticks;
  last_usec = now;
  initialized = TRUE;

  if (percent < 0.0)
    percent = 0.0;
  if (percent > 100.0 * (double) g_get_num_processors ())
    percent = 100.0 * (double) g_get_num_processors ();

  return percent;
}

gint64
sl_process_rss_kb (void)
{
  g_autofree char *contents = NULL;
  char *cursor;
  gint64 pages = 0;
  long page_size = sysconf (_SC_PAGESIZE);

  if (page_size <= 0)
    page_size = 4096;

  if (g_file_get_contents ("/proc/self/statm", &contents, NULL, NULL)) {
    /* size resident share text lib data dt */
    g_ascii_strtoull (contents, &cursor, 10);
    pages = g_ascii_strtoll (cursor, NULL, 10);
  }

  return (pages * page_size) / 1024;
}

gint64
sl_system_total_ram_kb (void)
{
  g_autofree char *contents = NULL;
  char *line;

  if (!g_file_get_contents ("/proc/meminfo", &contents, NULL, NULL))
    return 0;

  line = strstr (contents, "MemTotal:");
  if (!line)
    return 0;

  return g_ascii_strtoll (line + strlen ("MemTotal:"), NULL, 10);
}
