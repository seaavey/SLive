#include "stream.h"
#include "capture.h"
#include "encoder.h"

#include <stdarg.h>
#include <string.h>
#include <unistd.h>

#define PREVIEW_MAX_SIDE 768

static void
compute_preview_size (int req_w, int req_h, int *out_w, int *out_h)
{
  int w = req_w > 0 ? req_w : 720;
  int h = req_h > 0 ? req_h : 1280;
  int pw, ph;

  if (w >= h) {
    pw = w > PREVIEW_MAX_SIDE ? PREVIEW_MAX_SIDE : w;
    ph = (int) ((double) pw * (double) h / (double) w + 0.5);
  } else {
    ph = h > PREVIEW_MAX_SIDE ? PREVIEW_MAX_SIDE : h;
    pw = (int) ((double) ph * (double) w / (double) h + 0.5);
  }
  /* Round up to even dimensions for NV12 (4:2:0) compatibility. */
  pw = (pw + 1) & ~1;
  ph = (ph + 1) & ~1;
  if (pw < 2)
    pw = 2;
  if (ph < 2)
    ph = 2;
  *out_w = pw;
  *out_h = ph;
}

struct _SlEngine {
  GMutex lock;
  SlEngineState state;
  SlEngineMode mode;

  SlEngineRequest req;
  int portal_fd;

  GstElement *pipeline;
  GstElement *vtee;
  GstElement *preview_valve;
  GstElement *mic_volume;
  GstElement *desktop_volume;
  GstElement *encoder;
  GstElement *mux;

  GstElement *preview_sink;
  gboolean preview_active;
  gboolean audio_enabled;

  guint bus_watch_id;
  guint stop_idle_id;
  guint test_limit_id;

  GstPad *probe_in_pad;
  gulong probe_in_id;
  GstPad *probe_out_pad;
  gulong probe_out_id;
  GstPad *probe_bytes_pad;
  gulong probe_bytes_id;

  SlEngineStateFunc state_func;
  SlEngineErrorFunc error_func;
  SlEngineNoticeFunc notice_func;
  gpointer cb_data;

  SlSystemInfo *sysinfo;
  const SlEncoderInfo *encoder_info;
  guint fallback_depth;

  gint64 frames_in;
  gint64 frames_out;
  gint64 bytes_out;
  gint64 last_bytes;
  gint64 last_frames_out;
  gint64 last_sample_usec;
  gint64 start_usec;

  double mic_db;
  double desktop_db;
  double master_db;

  gboolean stopping;
  gboolean playing_reached;
  gboolean restart_after_stop;
  char *pending_error;
  char *pending_notice;
};


static inline void
atomic_inc64 (gint64 *p)
{
  __atomic_fetch_add (p, 1, __ATOMIC_RELAXED);
}

static inline void
atomic_add64 (gint64 *p, gint64 value)
{
  __atomic_fetch_add (p, value, __ATOMIC_RELAXED);
}

static inline gint64
atomic_get64 (const gint64 *p)
{
  return __atomic_load_n (p, __ATOMIC_RELAXED);
}

static inline void
atomic_set64 (gint64 *p, gint64 value)
{
  __atomic_store_n (p, value, __ATOMIC_RELAXED);
}

static void engine_teardown (SlEngine *engine);
static void engine_emit_state (SlEngine *engine, SlEngineState state);

/* -------------------------------------------------------------------- */
/* Request helpers                                                       */
/* -------------------------------------------------------------------- */

void
sl_engine_request_init (SlEngineRequest *req)
{
  memset (req, 0, sizeof (*req));
  req->portal_fd = -1;
  req->mic_volume = 1.0;
  req->desktop_volume = 1.0;
}

void
sl_engine_request_clear (SlEngineRequest *req)
{
  if (!req)
    return;
  g_free (req->window_xid);
  g_free (req->webcam_device);
  g_free (req->mic_device);
  g_free (req->desktop_device);
  g_free (req->rtmp_url);
  g_free (req->encoder_id);
  g_free (req->parent_window);
  g_free (req->test_output);
  memset (req, 0, sizeof (*req));
  req->portal_fd = -1;
}

static void
request_copy (SlEngineRequest *dst, const SlEngineRequest *src)
{
  *dst = *src;
  dst->window_xid = g_strdup (src->window_xid);
  dst->webcam_device = g_strdup (src->webcam_device);
  dst->mic_device = g_strdup (src->mic_device);
  dst->desktop_device = g_strdup (src->desktop_device);
  dst->rtmp_url = g_strdup (src->rtmp_url);
  dst->encoder_id = g_strdup (src->encoder_id);
  dst->parent_window = g_strdup (src->parent_window);
  dst->test_output = g_strdup (src->test_output);
  /* portal_fd is a borrowed fd number; engine->portal_fd owns and closes it. */
}

static void
request_clear_owned (SlEngine *engine)
{
  g_free (engine->req.window_xid);
  g_free (engine->req.webcam_device);
  g_free (engine->req.mic_device);
  g_free (engine->req.desktop_device);
  g_free (engine->req.rtmp_url);
  g_free (engine->req.encoder_id);
  g_free (engine->req.parent_window);
  g_free (engine->req.test_output);
  memset (&engine->req, 0, sizeof (engine->req));
  engine->req.portal_fd = -1;
}

static void
engine_release_portal_fd (SlEngine *engine)
{
  if (engine->portal_fd >= 0) {
    close (engine->portal_fd);
    engine->portal_fd = -1;
  }
  engine->req.portal_fd = -1;
}

void
sl_engine_request_from_config (SlEngineRequest *req, const SlConfig *cfg, SlEngineMode mode,
                               const char *stream_key, const char *encoder_id)
{
  sl_engine_request_init (req);
  req->mode = mode;
  req->source = cfg->source;
  req->window_xid = g_strdup (cfg->window_xid);
  req->webcam_device = g_strdup (cfg->webcam_device);
  req->webcam_width = cfg->webcam_width;
  req->webcam_height = cfg->webcam_height;
  req->webcam_fps = cfg->webcam_fps;
  req->webcam_mjpeg = cfg->webcam_mjpeg;
  req->mic_device = g_strdup (cfg->mic_device);
  req->mic_volume = cfg->mic_volume;
  req->mic_mute = cfg->mic_mute;
  req->desktop_device = g_strdup (cfg->desktop_device);
  req->desktop_volume = cfg->desktop_volume;
  req->desktop_mute = cfg->desktop_mute;
  req->width = cfg->width;
  req->height = cfg->height;
  req->fps = cfg->fps;
  req->bitrate_kbps = cfg->bitrate_kbps;
  req->fit_crop = cfg->fit_crop;
  req->encoder_id = g_strdup (encoder_id);

  if (mode == SL_ENGINE_MODE_LIVE)
    req->rtmp_url = sl_build_location (cfg->rtmp_url, stream_key);
}

char *
sl_engine_default_test_path (void)
{
  const char *base = g_get_user_special_dir (G_USER_DIRECTORY_VIDEOS);
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  g_autofree char *stamp = g_date_time_format (now, "%Y%m%d-%H%M%S");
  g_autofree char *name = g_strdup_printf ("seaavey-live-test-%s.flv", stamp);
  g_autofree char *dir = NULL;

  if (!base || !g_file_test (base, G_FILE_TEST_IS_DIR))
    base = g_get_home_dir ();
  dir = g_build_filename (base, NULL);
  return g_build_filename (dir, name, NULL);
}

/* -------------------------------------------------------------------- */
/* Lifecycle                                                             */
/* -------------------------------------------------------------------- */

static void
probe_detach (GstPad **pad, gulong *id)
{
  if (*pad && *id) {
    gst_pad_remove_probe (*pad, *id);
    *id = 0;
  }
  g_clear_object (pad);
}

SlEngine *
sl_engine_new (void)
{
  SlEngine *engine = g_new0 (SlEngine, 1);

  g_mutex_init (&engine->lock);
  engine->state = SL_ENGINE_IDLE;
  engine->mode = SL_ENGINE_MODE_PREVIEW;
  engine->preview_active = TRUE;
  engine->portal_fd = -1;
  engine->sysinfo = sl_system_info_new ();
  return engine;
}

void
sl_engine_free (SlEngine *engine)
{
  if (!engine)
    return;
  sl_engine_stop (engine);
  engine_release_portal_fd (engine);
  if (engine->preview_sink)
    gst_object_unref (engine->preview_sink);
  sl_system_info_free (engine->sysinfo);
  g_free (engine->pending_error);
  g_free (engine->pending_notice);
  g_mutex_clear (&engine->lock);
  g_free (engine);
}

void
sl_engine_set_callbacks (SlEngine *engine, SlEngineStateFunc state_func,
                         SlEngineErrorFunc error_func, SlEngineNoticeFunc notice_func,
                         gpointer user_data)
{
  if (!engine)
    return;
  engine->state_func = state_func;
  engine->error_func = error_func;
  engine->notice_func = notice_func;
  engine->cb_data = user_data;
}

void
sl_engine_set_preview_sink (SlEngine *engine, GstElement *sink)
{
  if (!engine)
    return;
  if (engine->preview_sink)
    gst_object_unref (engine->preview_sink);
  engine->preview_sink = sink ? gst_object_ref_sink (sink) : NULL;
}

SlEngineState
sl_engine_get_state (SlEngine *engine)
{
  SlEngineState state;

  g_mutex_lock (&engine->lock);
  state = engine->state;
  g_mutex_unlock (&engine->lock);
  return state;
}

SlEngineMode
sl_engine_get_mode (SlEngine *engine)
{
  SlEngineMode mode;

  g_mutex_lock (&engine->lock);
  mode = engine->mode;
  g_mutex_unlock (&engine->lock);
  return mode;
}

static void
engine_emit_state (SlEngine *engine, SlEngineState state)
{
  g_mutex_lock (&engine->lock);
  engine->state = state;
  g_mutex_unlock (&engine->lock);

  if (engine->state_func)
    engine->state_func (engine, state, engine->cb_data);
}

/* -------------------------------------------------------------------- */
/* Redaction                                                             */
/* -------------------------------------------------------------------- */

static char *
redact_secret (SlEngine *engine, const char *message)
{
  const char *location = engine->req.rtmp_url;
  const char *key;
  GString *out;
  const char *cursor;

  if (!message)
    return g_strdup ("");
  if (!location || !*location)
    return g_strdup (message);

  key = strrchr (location, '/');
  key = key ? key + 1 : location;

  out = g_string_new (NULL);
  cursor = message;
  while (*cursor) {
    const char *hit = NULL;
    gsize hit_len = 0;
    const char *replacement = NULL;

    if (key && *key) {
      const char *k = strstr (cursor, key);
      if (k) {
        hit = k;
        hit_len = strlen (key);
        replacement = "***";
      }
    }
    {
      const char *u = strstr (cursor, location);
      if (u && (!hit || u < hit)) {
        hit = u;
        hit_len = strlen (location);
        replacement = "rtmp://***/***";
      }
    }

    if (!hit) {
      g_string_append (out, cursor);
      break;
    }
    g_string_append_len (out, cursor, (gssize) (hit - cursor));
    g_string_append (out, replacement);
    cursor = hit + hit_len;
  }

  return g_string_free (out, FALSE);
}

/* -------------------------------------------------------------------- */
/* Element helpers                                                       */
/* -------------------------------------------------------------------- */

static GstElement *
make_el (SlEngine *engine, GstElement *pipeline, const char *factory, const char *name,
         GError **error)
{
  GstElement *el = gst_element_factory_make (factory, NULL);

  /* Names are optional labels here; GStreamer generates unique names when
   * NULL, which avoids clashes when the same chain is built more than once. */
  (void) engine;
  (void) name;
  if (!el) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                 "Plugin GStreamer '%s' tidak ditemukan. Pasang paket plugin GStreamer yang sesuai.",
                 factory);
    return NULL;
  }
  if (pipeline && !gst_bin_add (GST_BIN (pipeline), el)) {
    gst_object_unref (el);
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menambahkan '%s' ke pipeline", factory);
    return NULL;
  }
  return el;
}

static GstElement *
chain_add (SlEngine *engine, GstElement *pipeline, GstElement *after, GError **error,
           const char *factory_first, ...)
{
  va_list args;
  const char *factory;
  GstElement *first = NULL;
  GstElement *prev = after;
  int idx = 0;

  va_start (args, factory_first);
  for (factory = factory_first; factory != NULL; factory = va_arg (args, const char *)) {
    g_autofree char *name = g_strdup_printf ("%s_%d", factory, idx++);
    GstElement *el = make_el (engine, pipeline, factory, name, error);

    if (!el) {
      va_end (args);
      return NULL;
    }
    if (!first)
      first = el;
    if (prev && !gst_element_link (prev, el)) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menghubungkan elemen '%s'", factory);
      va_end (args);
      return NULL;
    }
    prev = el;
  }
  va_end (args);
  return first;
}

static GstElement *
caps_filter (SlEngine *engine, GstElement *pipeline, const char *caps_str, GError **error)
{
  GstElement *el = make_el (engine, pipeline, "capsfilter", "caps", error);
  GstCaps *caps;

  if (!el)
    return NULL;
  caps = gst_caps_from_string (caps_str);
  if (!caps) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Format caps tidak valid");
    return NULL;
  }
  g_object_set (el, "caps", caps, NULL);
  gst_caps_unref (caps);
  return el;
}

static GstPad *
link_to_mixer (GstElement *mixer, GstElement *src_el, GError **error, const char *what)
{
  GstPad *mixer_pad = gst_element_request_pad_simple (mixer, "sink_%u");
  GstPad *src_pad = gst_element_get_static_pad (src_el, "src");

  if (!mixer_pad || !src_pad || gst_pad_link (src_pad, mixer_pad) != GST_PAD_LINK_OK) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menghubungkan %s ke mixer audio", what);
    if (mixer_pad)
      gst_object_unref (mixer_pad);
    if (src_pad)
      gst_object_unref (src_pad);
    return NULL;
  }
  gst_object_unref (src_pad);
  return mixer_pad;
}

static void
link_mux_pad (GstElement *mux, GstElement *src_el, const char *mux_pad_name, GError **error)
{
  GstPad *mux_pad = gst_element_request_pad_simple (mux, mux_pad_name);
  GstPad *src_pad = gst_element_get_static_pad (src_el, "src");

  if (!mux_pad || !src_pad || gst_pad_link (src_pad, mux_pad) != GST_PAD_LINK_OK) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menautkan stream ke muxer FLV");
    if (mux_pad)
      gst_object_unref (mux_pad);
  }
  if (src_pad)
    gst_object_unref (src_pad);
  if (mux_pad)
    gst_object_unref (mux_pad);
}

/* -------------------------------------------------------------------- */
/* Pad probes                                                            */
/* -------------------------------------------------------------------- */

static GstPadProbeReturn
probe_count_in (GstPad *pad, GstPadProbeInfo *info, gpointer user_data)
{
  (void) pad;
  (void) info;
  atomic_inc64 (&((SlEngine *) user_data)->frames_in);
  return GST_PAD_PROBE_OK;
}

static GstPadProbeReturn
probe_count_out (GstPad *pad, GstPadProbeInfo *info, gpointer user_data)
{
  (void) pad;
  (void) info;
  atomic_inc64 (&((SlEngine *) user_data)->frames_out);
  return GST_PAD_PROBE_OK;
}

static GstPadProbeReturn
probe_count_bytes (GstPad *pad, GstPadProbeInfo *info, gpointer user_data)
{
  GstBuffer *buffer = GST_PAD_PROBE_INFO_BUFFER (info);

  (void) pad;
  if (buffer)
    atomic_add64 (&((SlEngine *) user_data)->bytes_out, (gint64) gst_buffer_get_size (buffer));
  return GST_PAD_PROBE_OK;
}

/* -------------------------------------------------------------------- */
/* Bus messages                                                          */
/* -------------------------------------------------------------------- */

static void
handle_level_message (SlEngine *engine, GstMessage *message)
{
  const GstStructure *s = gst_message_get_structure (message);
  const GValue *rms;
  const GValue *first;
  const char *src_name;
  double db;

  if (!s || !gst_structure_has_name (s, "level"))
    return;

  rms = gst_structure_get_value (s, "rms");
  if (!rms || !GST_VALUE_HOLDS_ARRAY (rms) || gst_value_array_get_size (rms) == 0)
    return;
  first = gst_value_array_get_value (rms, 0);
  if (!first || !G_VALUE_HOLDS_DOUBLE (first))
    return;

  db = g_value_get_double (first);
  if (db < -90.0)
    db = -90.0;
  if (db > 0.0)
    db = 0.0;

  src_name = GST_MESSAGE_SRC_NAME (message);
  if (!src_name)
    return;

  g_mutex_lock (&engine->lock);
  if (strstr (src_name, "miclevel"))
    engine->mic_db = db;
  else if (strstr (src_name, "desklevel"))
    engine->desktop_db = db;
  else if (strstr (src_name, "masterlevel"))
    engine->master_db = db;
  g_mutex_unlock (&engine->lock);
}

static void
map_error_text (SlEngine *engine, const char *raw, char **out)
{
  g_autofree char *clean = g_strstrip (g_strdup (raw ? raw : "Kesalahan tidak diketahui"));
  g_autofree char *redacted = redact_secret (engine, clean);

  if (strstr (redacted, "Connection refused") || strstr (redacted, "Koneksi ditolak") ||
      strstr (redacted, "Could not connect") || strstr (redacted, "Connection error") ||
      strstr (redacted, "Connection failed"))
    *out = g_strdup_printf ("Tidak dapat terhubung ke server streaming. Periksa URL, stream key, dan koneksi internet. (%s)", redacted);
  else if (strstr (redacted, "Cannot identify device") || strstr (redacted, "No such file"))
    *out = g_strdup_printf ("Perangkat tidak ditemukan atau tidak dapat dibuka. (%s)", redacted);
  else if (strstr (redacted, "Device or resource busy") || strstr (redacted, "Resource busy"))
    *out = g_strdup ("Perangkat sedang digunakan aplikasi lain. Tutup aplikasi yang memakai kamera atau mikrofon.");
  else if (strstr (redacted, "Could not resolve") || strstr (redacted, "Name or service not known") ||
           strstr (redacted, "failed to resolve"))
    *out = g_strdup_printf ("Nama server tidak dapat ditemukan. Periksa URL dan koneksi internet. (%s)", redacted);
  else if (strstr (redacted, "No space left"))
    *out = g_strdup ("Ruang penyimpanan habis saat menulis berkas tes.");
  else if (strstr (redacted, "defined target not found") ||
           strstr (redacted, "link to remote node was destroyed"))
    *out = g_strdup ("Sesi screen capture sudah tidak aktif. Klik \"Pilih ulang layar atau jendela\" untuk memilih sumber lagi.");
  else
    *out = g_strdup_printf ("Pipeline gagal: %s", redacted);
}

static gboolean engine_stop_idle (gpointer data);

static void
schedule_stop (SlEngine *engine, gboolean report_error, gboolean restart)
{
  engine->restart_after_stop = restart;
  if (!report_error)
    g_clear_pointer (&engine->pending_error, g_free);
  if (!engine->stop_idle_id)
    engine->stop_idle_id = g_idle_add (engine_stop_idle, engine);
}

static GstBusSyncReply
bus_sync_handler (GstBus *bus, GstMessage *message, gpointer user_data)
{
  SlEngine *engine = user_data;

  (void) bus;
  if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_ERROR && engine->stopping) {
    gst_message_unref (message);
    return GST_BUS_DROP;
  }
  return GST_BUS_PASS;
}

static gboolean
engine_bus_cb (GstBus *bus, GstMessage *message, gpointer user_data)
{
  SlEngine *engine = user_data;

  (void) bus;

  if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_UNKNOWN)
    return G_SOURCE_CONTINUE;

  switch (GST_MESSAGE_TYPE (message)) {
  case GST_MESSAGE_ERROR: {
    g_autoptr (GError) err = NULL;
    g_autofree char *debug = NULL;

    gst_message_parse_error (message, &err, &debug);

    if (engine->stopping)
      break;

    if (debug && *debug) {
      g_autofree char *redacted_debug = redact_secret (engine, debug);
      g_message ("GStreamer error: %s", redacted_debug);
    }

    g_free (engine->pending_error);
    map_error_text (engine, err ? err->message : NULL, &engine->pending_error);
    g_free (engine->pending_notice);
    engine->pending_notice = NULL;

    /* Hardware encoders can fail on this machine; retry with the next encoder. */
    if (engine->fallback_depth < 2 && engine->encoder_info &&
        engine->encoder_info->kind == SL_ENCODER_KIND_HW &&
        engine->mode != SL_ENGINE_MODE_PREVIEW &&
        engine->encoder && GST_MESSAGE_SRC (message) == GST_OBJECT (engine->encoder)) {
      const SlEncoderInfo *next = sl_system_info_next_fallback (engine->sysinfo, engine->encoder_info);

      if (next && next != engine->encoder_info) {
        engine->pending_notice = g_strdup_printf (
            "Encoder %s gagal dipakai. Beralih ke %s.", engine->encoder_info->label, next->label);
        g_free (engine->req.encoder_id);
        engine->req.encoder_id = g_strdup (next->id);
        engine->fallback_depth++;
        schedule_stop (engine, FALSE, TRUE);
        break;
      }
    }

    schedule_stop (engine, TRUE, FALSE);
    break;
  }
  case GST_MESSAGE_ELEMENT:
    handle_level_message (engine, message);
    break;
  case GST_MESSAGE_EOS:
    if (!engine->stopping && engine->mode == SL_ENGINE_MODE_TEST)
      schedule_stop (engine, FALSE, FALSE);
    break;
  case GST_MESSAGE_STATE_CHANGED: {
    GstState old_state, new_state, pending;

    gst_message_parse_state_changed (message, &old_state, &new_state, &pending);
    if (GST_MESSAGE_SRC (message) == GST_OBJECT (engine->pipeline) &&
        new_state == GST_STATE_PLAYING && !engine->playing_reached && !engine->stopping) {
      engine->playing_reached = TRUE;
      engine->start_usec = g_get_monotonic_time ();
      engine->last_sample_usec = engine->start_usec;
      engine->last_bytes = atomic_get64 (&engine->bytes_out);
      engine->last_frames_out = atomic_get64 (&engine->frames_out);

      if (engine->mode == SL_ENGINE_MODE_PREVIEW)
        engine_emit_state (engine, SL_ENGINE_PREVIEW);
      else if (engine->mode == SL_ENGINE_MODE_LIVE)
        engine_emit_state (engine, SL_ENGINE_LIVE);
      else
        engine_emit_state (engine, SL_ENGINE_TEST);
    }
    break;
  }
  default:
    break;
  }

  return G_SOURCE_CONTINUE;
}

/* -------------------------------------------------------------------- */
/* Audio branches                                                        */
/* -------------------------------------------------------------------- */

static gboolean
add_audio_source (SlEngine *engine, GstElement *pipeline, GstElement *mixer, const char *kind,
                  const char *device, double volume, gboolean mute, GError **error)
{
  g_autofree char *src_name = g_strdup_printf ("%ssrc", kind);
  g_autofree char *queue_name = g_strdup_printf ("%squeue", kind);
  g_autofree char *level_name = g_strdup_printf ("%slevel", kind);
  g_autofree char *vol_name = g_strdup_printf ("%svol", kind);
  GstElement *src = make_el (engine, pipeline, "pulsesrc", src_name, error);
  GstElement *queue, *conv, *res, *caps, *vol, *level;
  GstPad *mixer_pad;

  if (!src)
    return FALSE;

  if (device && *device)
    g_object_set (src, "device", device, NULL);
  g_object_set (src, "do-timestamp", TRUE, "provide-clock", FALSE, "buffer-time", (gint64) 100000,
                "latency-time", (gint64) 10000, NULL);

  queue = make_el (engine, pipeline, "queue", queue_name, error);
  if (!queue)
    return FALSE;
  g_object_set (queue, "max-size-buffers", 4u, "max-size-bytes", 0u, "max-size-time", (guint64) 0,
                "leaky", 2, NULL);

  conv = make_el (engine, pipeline, "audioconvert", NULL, error);
  res = conv ? make_el (engine, pipeline, "audioresample", NULL, error) : NULL;
  caps = res ? caps_filter (engine, pipeline,
                            "audio/x-raw,format=F32LE,rate=48000,channels=2,layout=interleaved",
                            error)
             : NULL;
  vol = caps ? make_el (engine, pipeline, "volume", vol_name, error) : NULL;
  level = vol ? make_el (engine, pipeline, "level", level_name, error) : NULL;

  if (!conv || !res || !caps || !vol || !level || !gst_element_link_many (src, queue, conv, res, caps, vol, level, NULL)) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                 "Gagal menyusun jalur audio %s",
                 strcmp (kind, "mic") == 0 ? "mikrofon" : "audio desktop");
    return FALSE;
  }

  g_object_set (vol, "volume", volume, "mute", mute, NULL);
  if (level_name && *level_name)
    gst_object_set_name (GST_OBJECT (level), level_name);
  g_object_set (level, "interval", (guint64) 200 * GST_MSECOND, "post-messages", TRUE, NULL);

  mixer_pad = link_to_mixer (mixer, level, error, strcmp (kind, "mic") == 0 ? "mikrofon" : "audio desktop");
  if (!mixer_pad)
    return FALSE;
  gst_object_unref (mixer_pad);

  if (strcmp (kind, "mic") == 0)
    engine->mic_volume = vol;
  else
    engine->desktop_volume = vol;

  return TRUE;
}

/* -------------------------------------------------------------------- */
/* Video branches                                                        */
/* -------------------------------------------------------------------- */

static GstElement *
build_video_source (SlEngine *engine, GstElement *pipeline, GError **error)
{
  SlEngineRequest *req = &engine->req;

  switch (req->source) {
  case SL_SOURCE_SCREEN:
  case SL_SOURCE_WINDOW: {
    GstElement *src;
    gboolean use_portal = req->portal_fd >= 0 && (req->portal_serial != 0 || req->portal_node != 0);
    gboolean is_x11 = !sl_session_is_wayland ();

    if (!use_portal && !is_x11) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   "Screen capture di Wayland membutuhkan izin portal. Pilih layar atau jendela lewat dialog berbagi.");
      return NULL;
    }

    if (use_portal) {
      GObjectClass *klass;

      src = make_el (engine, pipeline, "pipewiresrc", "pwsrc", error);
      if (!src)
        return NULL;
      g_object_set (src, "fd", req->portal_fd, "do-timestamp", TRUE, NULL);
      if (req->portal_serial != 0) {
        g_autofree char *serial_str = g_strdup_printf ("%" G_GUINT64_FORMAT, req->portal_serial);
        g_object_set (src, "target-object", serial_str, NULL);
      } else {
        g_autofree char *node_str = g_strdup_printf ("%u", req->portal_node);
        g_object_set (src, "path", node_str, NULL);
      }
      klass = G_OBJECT_GET_CLASS (src);
      if (g_object_class_find_property (klass, "keepalive-time"))
        g_object_set (src, "keepalive-time", 250, NULL);
      if (g_object_class_find_property (klass, "client-name"))
        g_object_set (src, "client-name", "Seaavey LIVE", NULL);
      if (g_object_class_find_property (klass, "stream-properties")) {
        GstStructure *props = gst_structure_new ("props", "node.dont-fallback",
                                                 G_TYPE_BOOLEAN, TRUE, NULL);
        g_object_set (src, "stream-properties", props, NULL);
        gst_structure_free (props);
      }
    } else {
#ifdef HAVE_X11
      const char *display = g_getenv ("DISPLAY");

      src = make_el (engine, pipeline, "ximagesrc", "x11src", error);
      if (!src)
        return NULL;
      g_object_set (src, "show-pointer", TRUE, "do-timestamp", TRUE, NULL);
      if (display && *display)
        g_object_set (src, "display-name", display, NULL);

      if (req->source == SL_SOURCE_WINDOW) {
        guint64 xid = 0;

        if (!req->window_xid || !*req->window_xid ||
            !g_ascii_string_to_unsigned (req->window_xid, 10, 1, G_MAXUINT64, &xid, NULL)) {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                       "Jendela belum dipilih. Pilih jendela yang ingin ditangkap.");
          return NULL;
        }
        g_object_set (src, "xid", xid, NULL);
      }
#else
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   "Dukungan X11 tidak tersedia pada build ini");
      return NULL;
#endif
    }
    return src;
  }
  case SL_SOURCE_WEBCAM: {
    GstElement *src, *caps;
    g_autofree char *caps_str = NULL;
    GstCaps *gst_caps;

    if (!req->webcam_device || !*req->webcam_device) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                   "Kamera belum dipilih. Pilih perangkat kamera terlebih dahulu.");
      return NULL;
    }
    if (!g_file_test (req->webcam_device, G_FILE_TEST_EXISTS)) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                   "Kamera tidak ditemukan (%s). Pastikan perangkat terhubung.", req->webcam_device);
      return NULL;
    }

    src = make_el (engine, pipeline, "v4l2src", "cam", error);
    if (!src)
      return NULL;
    g_object_set (src, "device", req->webcam_device, NULL);

    caps = make_el (engine, pipeline, "capsfilter", "camcaps", error);
    if (!caps)
      return NULL;
    caps_str = g_strdup_printf ("%s,width=%d,height=%d,framerate=%d/1",
                                req->webcam_mjpeg ? "image/jpeg" : "video/x-raw", req->webcam_width,
                                req->webcam_height, req->webcam_fps);
    gst_caps = gst_caps_from_string (caps_str);
    if (!gst_caps) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Format kamera tidak valid");
      return NULL;
    }
    g_object_set (caps, "caps", gst_caps, NULL);
    gst_caps_unref (gst_caps);
    if (!gst_element_link (src, caps)) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   "Kamera tidak mendukung %dx%d @ %d fps", req->webcam_width, req->webcam_height,
                   req->webcam_fps);
      return NULL;
    }

    if (req->webcam_mjpeg) {
      GstElement *dec = chain_add (engine, pipeline, caps, error, "jpegdec", NULL);
      if (!dec)
        return NULL;
      return dec;
    }
    return caps;
  }
  case SL_SOURCE_TEST: {
    GstElement *src = make_el (engine, pipeline, "videotestsrc", "testsrc", error);

    if (!src)
      return NULL;
    g_object_set (src, "is-live", TRUE, "pattern", 0, NULL);
    return src;
  }
  default:
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Sumber video tidak dikenal");
    return NULL;
  }
}

/* Scaled output producing NV12 at the configured size. */
static GstElement *
append_scaled_output (SlEngine *engine, GstElement *pipeline, GstElement *tail, gboolean va_path,
                      gboolean add_borders, GstElement **crop_out, GError **error)
{
  SlEngineRequest *req = &engine->req;
  GstElement *el;
  g_autofree char *caps = NULL;

  if (crop_out)
    *crop_out = NULL;

  if (req->fit_crop) {
    el = make_el (engine, pipeline, "aspectratiocrop", NULL, error);
    if (!el)
      return NULL;
    g_object_set (el, "aspect-ratio", (gint) req->width, (gint) req->height, NULL);
    if (!gst_element_link (tail, el)) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menghubungkan crop video");
      return NULL;
    }
    if (crop_out)
      *crop_out = el;
    tail = el;
  }

  if (va_path) {
    el = make_el (engine, pipeline, "vapostproc", "vapostproc", error);
    if (!el)
      return NULL;
    g_object_set (el, "add-borders", add_borders && !req->fit_crop, NULL);
    if (!gst_element_link (tail, el)) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menghubungkan VA postproc");
      return NULL;
    }
    caps = g_strdup_printf (
        "video/x-raw(memory:VAMemory),format=NV12,width=%d,height=%d,framerate=%d/1,"
        "pixel-aspect-ratio=1/1", req->width, req->height, req->fps);
  } else {
    el = make_el (engine, pipeline, "videoconvertscale", "vcs", error);
    if (!el)
      return NULL;
    g_object_set (el, "add-borders", add_borders && !req->fit_crop, NULL);
    if (!gst_element_link (tail, el)) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menghubungkan pengubah skala video");
      return NULL;
    }
    caps = g_strdup_printf (
        "video/x-raw,format=NV12,width=%d,height=%d,framerate=%d/1,pixel-aspect-ratio=1/1",
        req->width, req->height, req->fps);
  }

  tail = el;
  el = caps_filter (engine, pipeline, caps, error);
  if (!el)
    return NULL;
  if (!gst_element_link (tail, el)) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                 "Video tidak dapat diskalakan ke %dx%d @ %d fps", req->width, req->height, req->fps);
    return NULL;
  }
  return el;
}

static GstElement *
build_preview_branch (SlEngine *engine, GstElement *pipeline, GstElement *tee, GError **error)
{
  SlEngineRequest *req = &engine->req;
  GstElement *queue = make_el (engine, pipeline, "queue", "pvqueue", error);
  GstElement *valve, *tail, *conv, *caps;
  g_autofree char *caps_str = NULL;
  GstPad *tee_pad, *queue_sink;

  if (!queue)
    return NULL;
  g_object_set (queue, "max-size-buffers", 2u, "max-size-bytes", 0u, "max-size-time", (guint64) 0,
                "leaky", 2, NULL);

  valve = make_el (engine, pipeline, "valve", "pvvalve", error);
  if (!valve)
    return NULL;
  g_object_set (valve, "drop", !engine->preview_active, NULL);
  if (!gst_element_link (queue, valve)) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menyiapkan cabang preview");
    return NULL;
  }
  tail = valve;

  tee_pad = gst_element_request_pad_simple (tee, "src_%u");
  queue_sink = gst_element_get_static_pad (queue, "sink");
  if (!tee_pad || !queue_sink || gst_pad_link (tee_pad, queue_sink) != GST_PAD_LINK_OK) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menautkan cabang preview");
    if (tee_pad)
      gst_object_unref (tee_pad);
    if (queue_sink)
      gst_object_unref (queue_sink);
    return NULL;
  }
  gst_object_unref (tee_pad);
  gst_object_unref (queue_sink);

  if (req->fit_crop) {
    GstElement *crop = make_el (engine, pipeline, "aspectratiocrop", "pvcrop", error);
    if (!crop)
      return NULL;
    g_object_set (crop, "aspect-ratio", (gint) req->width, (gint) req->height, NULL);
    if (!gst_element_link (tail, crop)) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menyiapkan crop preview");
      return NULL;
    }
    tail = crop;
  }

  conv = make_el (engine, pipeline, "videoconvertscale", "pvscale", error);
  if (!conv)
    return NULL;
  g_object_set (conv, "add-borders", !req->fit_crop, NULL);
  if (!gst_element_link (tail, conv)) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menyiapkan skala preview");
    return NULL;
  }

  {
    int pw, ph;

    compute_preview_size (req->width, req->height, &pw, &ph);
    caps_str = g_strdup_printf (
        "video/x-raw,format=NV12,width=%d,height=%d,framerate=%d/1,pixel-aspect-ratio=1/1", pw, ph,
        req->fps);
  }
  caps = caps_filter (engine, pipeline, caps_str, error);
  if (!caps)
    return NULL;
  if (!gst_element_link (conv, caps)) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menyiapkan caps preview");
    return NULL;
  }

  if (!gst_bin_add (GST_BIN (pipeline), engine->preview_sink) ||
      !gst_element_link (caps, engine->preview_sink)) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menautkan preview ke GTK");
    return NULL;
  }

  engine->preview_valve = valve;
  return caps;
}

/* -------------------------------------------------------------------- */
/* Pipeline construction                                                 */
/* -------------------------------------------------------------------- */

static GstElement *
pick_aac_encoder (SlEngine *engine, GstElement *pipeline, const char *aac_element,
                  GstElement *caps, GError **error)
{
  GstElement *enc = make_el (engine, pipeline, aac_element, "aacenc", error);

  if (!enc)
    return NULL;
  if (strcmp (aac_element, "fdkaacenc") == 0)
    g_object_set (enc, "bitrate", 128000, "rate-control", 0 /* cbr */, NULL);
  else
    g_object_set (enc, "bitrate", 128000, NULL);
  if (!gst_element_link (caps, enc)) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                 "Encoder AAC tidak dapat menerima format audio 48 kHz stereo");
    return NULL;
  }
  return enc;
}

static gboolean
engine_build (SlEngine *engine, GError **error)
{
  SlEngineRequest *req = &engine->req;
  GstElement *pipeline = gst_pipeline_new ("seaavey-live");
  GstElement *vsrc, *vrate, *vrate_caps, *vtee = NULL, *vchain;
  GstElement *mux = NULL, *sink = NULL, *enc = NULL;
  const SlEncoderInfo *enc_info = NULL;
  gboolean encoding = req->mode != SL_ENGINE_MODE_PREVIEW;
  gboolean va_path = FALSE;
  g_autofree char *caps_str = NULL;
  GstBus *bus;

  if (!pipeline) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal membuat pipeline");
    return FALSE;
  }

  engine->pipeline = pipeline;
  bus = gst_element_get_bus (pipeline);
  gst_bus_set_sync_handler (bus, bus_sync_handler, engine, NULL);
  gst_object_unref (bus);

  vsrc = build_video_source (engine, pipeline, error);
  if (!vsrc)
    goto fail;

  vrate = chain_add (engine, pipeline, vsrc, error, "videorate", NULL);
  if (!vrate)
    goto fail;
  caps_str = g_strdup_printf ("video/x-raw,framerate=%d/1,pixel-aspect-ratio=1/1", req->fps);
  vrate_caps = caps_filter (engine, pipeline, caps_str, error);
  if (!vrate_caps || !gst_element_link (vrate, vrate_caps))
    goto fail;

  if (encoding) {
    enc_info = sl_system_info_pick_encoder (engine->sysinfo, req->encoder_id);
    if (!enc_info) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                   "Encoder H.264 tidak tersedia. Pasang plugin GStreamer VA-API atau x264.");
      goto fail;
    }
    va_path = g_str_has_prefix (enc_info->element, "va");
    if (va_path) {
      GstElementFactory *f = gst_element_factory_find ("vapostproc");
      if (f)
        gst_object_unref (f);
      else
        va_path = FALSE;
    }

    vtee = make_el (engine, pipeline, "tee", "vtee", error);
    if (!vtee)
      goto fail;
    {
      GstElement *pre_queue = make_el (engine, pipeline, "queue", "encqueue", error);
      if (!pre_queue)
        goto fail;
      g_object_set (pre_queue, "max-size-buffers", 2u, "max-size-bytes", 0u,
                    "max-size-time", (guint64) 0, "leaky", 2, NULL);
      if (!gst_element_link (vrate_caps, pre_queue) || !gst_element_link (pre_queue, vtee)) {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menyiapkan cabang encoder");
        goto fail;
      }
    }
    engine->vtee = vtee;

    if (engine->preview_sink) {
      vchain = build_preview_branch (engine, pipeline, vtee, error);
      if (!vchain)
        goto fail;
    }

    {
      GstElement *enc_in = append_scaled_output (engine, pipeline, vtee, va_path, TRUE, NULL, error);
      if (!enc_in)
        goto fail;
      vchain = enc_in;
    }

    enc = make_el (engine, pipeline, enc_info->element, "enc", error);
    if (!enc)
      goto fail;
    if (!sl_encoder_configure (enc, enc_info, req->bitrate_kbps, req->fps)) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Encoder %s tidak didukung",
                   enc_info->label);
      goto fail;
    }
    if (!gst_element_link (vchain, enc)) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                   "Encoder %s tidak dapat menerima format video %dx%d NV12", enc_info->label,
                   req->width, req->height);
      goto fail;
    }
    engine->encoder = enc;
    engine->encoder_info = enc_info;

    {
      GstElement *parse = chain_add (engine, pipeline, enc, error, "h264parse", NULL);
      if (!parse)
        goto fail;
      g_object_set (parse, "config-interval", -1, NULL);
      enc = parse;
    }

    mux = make_el (engine, pipeline, "flvmux", "mux", error);
    if (!mux)
      goto fail;
    g_object_set (mux, "streamable", TRUE, NULL);
    engine->mux = mux;
    link_mux_pad (mux, enc, "video", error);
    if (error && *error)
      goto fail;

    {
      GstPad *enc_src = gst_element_get_static_pad (enc, "src");
      if (enc_src) {
        engine->probe_out_pad = gst_object_ref (enc_src);
        engine->probe_out_id = gst_pad_add_probe (enc_src, GST_PAD_PROBE_TYPE_BUFFER,
                                                 probe_count_out, engine, NULL);
        gst_object_unref (enc_src);
      }
    }

    if (req->mode == SL_ENGINE_MODE_LIVE) {
      if (!req->rtmp_url || !*req->rtmp_url) {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                     "URL RTMP dan stream key belum diisi");
        goto fail;
      }
      sink = make_el (engine, pipeline, "rtmp2sink", "rtmpsink", error);
      if (!sink)
        goto fail;
      g_object_set (sink, "location", req->rtmp_url, "timeout", 8u, NULL);
      if (!gst_element_link (mux, sink)) {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menautkan ke rtmp2sink");
        goto fail;
      }
    } else {
      if (!req->test_output || !*req->test_output) {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                     "Lokasi berkas tes lokal tidak ditentukan");
        goto fail;
      }
      sink = make_el (engine, pipeline, "filesink", "filesink", error);
      if (!sink)
        goto fail;
      g_object_set (sink, "location", req->test_output, "async", FALSE, "sync", FALSE, NULL);
      if (!gst_element_link (mux, sink)) {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menautkan ke filesink");
        goto fail;
      }
    }

    {
      gboolean want_mic = req->source != SL_SOURCE_TEST && req->mic_device && *req->mic_device;
      gboolean want_desk = req->source != SL_SOURCE_TEST && req->desktop_device &&
                           *req->desktop_device;
      gboolean want_tone = req->source == SL_SOURCE_TEST ||
                           (req->mode == SL_ENGINE_MODE_TEST && !want_mic && !want_desk);

      if (want_mic || want_desk || want_tone) {
        GstElement *mixer, *acaps, *alevel, *aconv, *aenc, *aparse;
        GstElement *ap;
        const char *aac_element = sl_aac_encoder_element ();

        if (!aac_element) {
          g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                       "Encoder AAC tidak tersedia. Pasang gst-plugins-bad (fdkaacenc) atau gst-libav.");
          goto fail;
        }

        mixer = make_el (engine, pipeline, "audiomixer", "amixer", error);
        if (!mixer)
          goto fail;
        g_object_set (mixer, "latency", (guint64) 20 * GST_MSECOND, NULL);

        if (want_mic && !add_audio_source (engine, pipeline, mixer, "mic", req->mic_device,
                                           req->mic_volume, req->mic_mute, error))
          goto fail;
        if (want_desk && !add_audio_source (engine, pipeline, mixer, "desk", req->desktop_device,
                                            req->desktop_volume, req->desktop_mute, error))
          goto fail;

        if (want_tone) {
          GstElement *tone = chain_add (engine, pipeline, NULL, error, "audiotestsrc", NULL);
          GstElement *tone_caps = NULL;
          GstPad *mixer_pad;

          if (!tone)
            goto fail;
          g_object_set (tone, "is-live", TRUE, "wave", 0, "volume", 0.25, NULL);
          tone_caps = caps_filter (engine, pipeline,
                                   "audio/x-raw,format=F32LE,rate=48000,channels=2,layout=interleaved",
                                   error);
          if (!tone_caps || !gst_element_link (tone, tone_caps))
            goto fail;
          mixer_pad = link_to_mixer (mixer, tone_caps, error, "sumber nada uji");
          if (!mixer_pad)
            goto fail;
          gst_object_unref (mixer_pad);
        }

        acaps = caps_filter (engine, pipeline,
                             "audio/x-raw,format=F32LE,rate=48000,channels=2,layout=interleaved", error);
        if (!acaps || !gst_element_link (mixer, acaps))
          goto fail;

        alevel = chain_add (engine, pipeline, acaps, error, "level", NULL);
        if (!alevel)
          goto fail;
        gst_object_set_name (GST_OBJECT (alevel), "masterlevel");
        g_object_set (alevel, "interval", (guint64) 200 * GST_MSECOND, "post-messages", TRUE, NULL);

        aconv = chain_add (engine, pipeline, alevel, error, "audioconvert", NULL);
        if (!aconv)
          goto fail;

        if (strcmp (aac_element, "fdkaacenc") == 0) {
          ap = caps_filter (engine, pipeline,
                            "audio/x-raw,format=S16LE,rate=48000,channels=2,layout=interleaved", error);
        } else {
          ap = caps_filter (engine, pipeline,
                            "audio/x-raw,format=F32LE,rate=48000,channels=2,layout=interleaved", error);
        }
        if (!ap || !gst_element_link (aconv, ap))
          goto fail;

        aenc = pick_aac_encoder (engine, pipeline, aac_element, ap, error);
        if (!aenc)
          goto fail;
        aparse = chain_add (engine, pipeline, aenc, error, "aacparse", NULL);
        if (!aparse)
          goto fail;
        link_mux_pad (mux, aparse, "audio", error);
        if (error && *error)
          goto fail;
        engine->audio_enabled = TRUE;
      }
    }

    {
      GstElement *msrc_el = mux;
      GstPad *msrc = gst_element_get_static_pad (msrc_el, "src");
      if (msrc) {
        engine->probe_bytes_pad = gst_object_ref (msrc);
        engine->probe_bytes_id = gst_pad_add_probe (msrc, GST_PAD_PROBE_TYPE_BUFFER,
                                                   probe_count_bytes, engine, NULL);
        gst_object_unref (msrc);
      }
    }
  } else {
    /* Preview only. */
    if (!engine->preview_sink) {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Sink preview belum tersedia");
      goto fail;
    }
    {
      GstElement *tail = vrate_caps, *scale, *caps;

      if (req->fit_crop) {
        GstElement *crop = chain_add (engine, pipeline, tail, error, "aspectratiocrop", NULL);

        if (!crop)
          goto fail;
        g_object_set (crop, "aspect-ratio", (gint) req->width, (gint) req->height, NULL);
        tail = crop;
      }

      scale = chain_add (engine, pipeline, tail, error, "videoconvertscale", NULL);
      if (!scale)
        goto fail;
      g_object_set (scale, "add-borders", !req->fit_crop, NULL);

      {
        int pw, ph;

        compute_preview_size (req->width, req->height, &pw, &ph);
        caps_str = g_strdup_printf (
            "video/x-raw,format=NV12,width=%d,height=%d,framerate=%d/1,pixel-aspect-ratio=1/1",
            pw, ph, req->fps);
      }
      caps = caps_filter (engine, pipeline, caps_str, error);
      if (!caps || !gst_element_link (scale, caps))
        goto fail;
      if (!gst_bin_add (GST_BIN (pipeline), engine->preview_sink) ||
          !gst_element_link (caps, engine->preview_sink)) {
        g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal menautkan preview ke GTK");
        goto fail;
      }
      engine->preview_valve = NULL;
      engine->audio_enabled = FALSE;
    }
  }

  {
    GstPad *in_pad = gst_element_get_static_pad (vtee ? vtee : vrate_caps, "sink");

    if (!in_pad) {
      /* tee has no sink pad request through get_static_pad on some names? it does; fallback */
      in_pad = gst_element_get_static_pad (vtee ? vtee : vrate_caps, "src");
    }
    if (in_pad) {
      engine->probe_in_pad = gst_object_ref (in_pad);
      engine->probe_in_id = gst_pad_add_probe (in_pad, GST_PAD_PROBE_TYPE_BUFFER,
                                               probe_count_in, engine, NULL);
      gst_object_unref (in_pad);
    }
  }

  return TRUE;

fail:
  engine->encoder = NULL;
  engine->mux = NULL;
  engine->vtee = NULL;
  engine->preview_valve = NULL;
  engine->mic_volume = NULL;
  engine->desktop_volume = NULL;
  return FALSE;
}

/* -------------------------------------------------------------------- */
/* Start / stop                                                          */
/* -------------------------------------------------------------------- */

static void
engine_reset_counters (SlEngine *engine)
{
  atomic_set64 (&engine->frames_in, 0);
  atomic_set64 (&engine->frames_out, 0);
  atomic_set64 (&engine->bytes_out, 0);
  engine->last_bytes = 0;
  engine->last_frames_out = 0;
  engine->last_sample_usec = g_get_monotonic_time ();
  engine->start_usec = engine->last_sample_usec;
  engine->mic_db = -90.0;
  engine->desktop_db = -90.0;
  engine->master_db = -90.0;
}

static void
engine_teardown (SlEngine *engine)
{
  if (!engine->pipeline)
    return;

  engine->stopping = TRUE;
  if (engine->bus_watch_id) {
    g_source_remove (engine->bus_watch_id);
    engine->bus_watch_id = 0;
  }

  gst_element_set_state (engine->pipeline, GST_STATE_NULL);
  gst_element_get_state (engine->pipeline, NULL, NULL, GST_CLOCK_TIME_NONE);

  if (engine->preview_sink) {
    GstObject *parent = gst_element_get_parent (engine->preview_sink);
    if (parent == GST_OBJECT (engine->pipeline))
      gst_bin_remove (GST_BIN (engine->pipeline), engine->preview_sink);
    g_clear_object (&parent);
  }

  probe_detach (&engine->probe_in_pad, &engine->probe_in_id);
  probe_detach (&engine->probe_out_pad, &engine->probe_out_id);
  probe_detach (&engine->probe_bytes_pad, &engine->probe_bytes_id);

  gst_object_unref (engine->pipeline);
  engine->pipeline = NULL;
  engine->vtee = NULL;
  engine->preview_valve = NULL;
  engine->mic_volume = NULL;
  engine->desktop_volume = NULL;
  engine->encoder = NULL;
  engine->mux = NULL;
  engine->encoder_info = NULL;
  engine->playing_reached = FALSE;
  /* The portal fd stays open across restarts (encoder fallback) and is
   * released once the engine finally becomes idle. */
}

static gboolean
engine_build_and_play (SlEngine *engine, GError **error)
{
  GstStateChangeReturn ret;
  GstBus *bus;

  if (!engine_build (engine, error)) {
    engine->stopping = TRUE;
    engine_teardown (engine);
    engine->stopping = FALSE;
    return FALSE;
  }

  bus = gst_element_get_bus (engine->pipeline);
  engine->bus_watch_id = gst_bus_add_watch (bus, engine_bus_cb, engine);
  gst_object_unref (bus);

  engine->stopping = FALSE;
  ret = gst_element_set_state (engine->pipeline, GST_STATE_PLAYING);
  if (ret == GST_STATE_CHANGE_FAILURE) {
    GstBus *err_bus = gst_element_get_bus (engine->pipeline);
    GstMessage *msg = err_bus ? gst_bus_pop_filtered (err_bus, GST_MESSAGE_ERROR) : NULL;

    if (msg) {
      g_autoptr (GError) gst_err = NULL;
      g_autofree char *debug = NULL;
      g_autofree char *mapped = NULL;

      gst_message_parse_error (msg, &gst_err, &debug);
      if (debug && *debug) {
        g_autofree char *redacted_debug = redact_secret (engine, debug);
        g_message ("GStreamer start error: %s", redacted_debug);
      }
      map_error_text (engine, gst_err ? gst_err->message : NULL, &mapped);
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, mapped);
      gst_message_unref (msg);
    } else {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Pipeline gagal dimulai");
    }
    if (err_bus)
      gst_object_unref (err_bus);
    engine_teardown (engine);
    return FALSE;
  }
  return TRUE;
}

gboolean
sl_engine_start (SlEngine *engine, const SlEngineRequest *req, GError **error)
{
  SlEngineState state;

  g_return_val_if_fail (engine != NULL, FALSE);
  g_return_val_if_fail (req != NULL, FALSE);
  if (error)
    *error = NULL;

  state = sl_engine_get_state (engine);
  if (state != SL_ENGINE_IDLE) {
    if (req->portal_fd >= 0)
      close (req->portal_fd);
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_BUSY, "Pipeline masih berjalan");
    return FALSE;
  }

  engine->fallback_depth = 0;
  engine->portal_fd = req->portal_fd;
  request_copy (&engine->req, req);
  engine->mode = req->mode;
  g_clear_pointer (&engine->pending_error, g_free);
  g_clear_pointer (&engine->pending_notice, g_free);
  engine->restart_after_stop = FALSE;
  engine_reset_counters (engine);

  engine_emit_state (engine, SL_ENGINE_STARTING);

  if (!engine_build_and_play (engine, error)) {
    request_clear_owned (engine);
    engine_release_portal_fd (engine);
    engine_emit_state (engine, SL_ENGINE_IDLE);
    return FALSE;
  }

  return TRUE;
}

static gboolean
engine_stop_idle (gpointer data)
{
  SlEngine *engine = data;
  gboolean restart;

  engine->stop_idle_id = 0;
  restart = engine->restart_after_stop;
  engine->restart_after_stop = FALSE;

  engine->stopping = TRUE;
  engine_teardown (engine);
  engine->stopping = FALSE;

  if (restart) {
    g_autoptr (GError) error = NULL;

    engine_reset_counters (engine);
    engine_emit_state (engine, SL_ENGINE_STARTING);
    if (engine_build_and_play (engine, &error)) {
      if (engine->pending_notice && engine->notice_func)
        engine->notice_func (engine, engine->pending_notice, engine->cb_data);
      g_clear_pointer (&engine->pending_notice, g_free);
      return G_SOURCE_REMOVE;
    }
    if (!engine->pending_error)
      map_error_text (engine, error ? error->message : "Pipeline gagal dimulai", &engine->pending_error);
  }

  {
    char *error_msg = g_steal_pointer (&engine->pending_error);
    char *notice = g_steal_pointer (&engine->pending_notice);

    request_clear_owned (engine);
    engine_release_portal_fd (engine);
    engine->fallback_depth = 0;
    engine_emit_state (engine, SL_ENGINE_IDLE);

    if (error_msg && engine->error_func)
      engine->error_func (engine, error_msg, engine->cb_data);
    else if (notice && engine->notice_func)
      engine->notice_func (engine, notice, engine->cb_data);

    g_free (error_msg);
    g_free (notice);
  }

  return G_SOURCE_REMOVE;
}

void
sl_engine_stop (SlEngine *engine)
{
  if (!engine)
    return;

  if (engine->stop_idle_id) {
    g_source_remove (engine->stop_idle_id);
    engine->stop_idle_id = 0;
  }
  engine->restart_after_stop = FALSE;

  if (!engine->pipeline) {
    engine_release_portal_fd (engine);
    if (sl_engine_get_state (engine) != SL_ENGINE_IDLE)
      engine_emit_state (engine, SL_ENGINE_IDLE);
    return;
  }

  engine->stopping = TRUE;
  engine_teardown (engine);
  engine->stopping = FALSE;
  request_clear_owned (engine);
  engine_release_portal_fd (engine);
  g_clear_pointer (&engine->pending_error, g_free);
  g_clear_pointer (&engine->pending_notice, g_free);
  engine->fallback_depth = 0;
  engine_emit_state (engine, SL_ENGINE_IDLE);
}

/* -------------------------------------------------------------------- */
/* Runtime controls                                                      */
/* -------------------------------------------------------------------- */

void
sl_engine_set_preview_active (SlEngine *engine, gboolean active)
{
  engine->preview_active = active;
  if (engine->preview_valve)
    g_object_set (engine->preview_valve, "drop", !active, NULL);
}

void
sl_engine_update_audio (SlEngine *engine, gboolean mic, double volume, gboolean mute)
{
  GstElement *vol_el = mic ? engine->mic_volume : engine->desktop_volume;

  if (vol_el)
    g_object_set (vol_el, "volume", volume, "mute", mute, NULL);
}

void
sl_engine_sample_stats (SlEngine *engine, SlEngineStats *stats)
{
  gint64 now = g_get_monotonic_time ();
  gint64 frames_out = atomic_get64 (&engine->frames_out);
  gint64 frames_in = atomic_get64 (&engine->frames_in);
  gint64 bytes = atomic_get64 (&engine->bytes_out);
  double dt = (double) (now - engine->last_sample_usec) / 1e6;
  gboolean encoding = engine->mode != SL_ENGINE_MODE_PREVIEW;

  memset (stats, 0, sizeof (*stats));
  stats->mic_db = -90.0;
  stats->desktop_db = -90.0;
  stats->master_db = -90.0;

  if (engine->state != SL_ENGINE_LIVE && engine->state != SL_ENGINE_TEST &&
      engine->state != SL_ENGINE_PREVIEW)
    return;

  if (dt <= 0.001)
    dt = 0.001;

  stats->frames_in = (guint64) frames_in;
  stats->frames_out = (guint64) frames_out;

  if (encoding) {
    stats->fps = (guint) ((double) (frames_out - engine->last_frames_out) / dt + 0.5);
    stats->kbps = (guint) (((double) (bytes - engine->last_bytes) * 8.0) / dt / 1000.0 + 0.5);
    stats->dropped = (guint64) (frames_in > frames_out ? frames_in - frames_out : 0);
  } else {
    stats->fps = (guint) ((double) (frames_in - engine->last_frames_out) / dt + 0.5);
    stats->kbps = 0;
    stats->dropped = 0;
  }
  stats->bytes_out = (guint64) bytes;
  stats->duration_ms = engine->start_usec ? (now - engine->start_usec) / 1000 : 0;

  g_mutex_lock (&engine->lock);
  stats->mic_db = engine->mic_db;
  stats->desktop_db = engine->desktop_db;
  stats->master_db = engine->master_db;
  g_mutex_unlock (&engine->lock);

  if (engine->encoder_info) {
    g_strlcpy (stats->encoder_label, engine->encoder_info->label, sizeof (stats->encoder_label));
    g_strlcpy (stats->encoder_element, engine->encoder_info->element, sizeof (stats->encoder_element));
    stats->hardware = engine->encoder_info->kind == SL_ENCODER_KIND_HW;
    stats->fallback_used = engine->fallback_depth > 0;
  }

  engine->last_frames_out = encoding ? frames_out : frames_in;
  engine->last_bytes = bytes;
  engine->last_sample_usec = now;
}