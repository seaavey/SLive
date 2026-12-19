#include "stream.h"
#include "system_info.h"

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

typedef struct {
  GMainLoop *loop;
  GString *error;
  GString *notice;
  gboolean saw_state[8];
  gboolean done;
} RunState;

static void
on_state (SlEngine *engine, SlEngineState state, gpointer user_data)
{
  RunState *st = user_data;

  (void) engine;
  if ((gsize) state < G_N_ELEMENTS (st->saw_state))
    st->saw_state[state] = TRUE;
}

static void
on_error (SlEngine *engine, const char *message, gpointer user_data)
{
  RunState *st = user_data;

  (void) engine;
  g_string_append (st->error, message ? message : "?");
  st->done = TRUE;
  g_main_loop_quit (st->loop);
}

static void
on_notice (SlEngine *engine, const char *message, gpointer user_data)
{
  RunState *st = user_data;

  (void) engine;
  if (message)
    g_string_append (st->notice, message);
}

/* Runs a TEST recording from the source to a file and returns the size. */
static gint64
run_test_recording (const char *encoder_id, guint seconds)
{
  g_autofree char *path = NULL;
  g_autoptr (GError) error = NULL;
  SlEngineRequest req;
  SlEngine *engine = sl_engine_new ();
  RunState st = {0};
  GStatBuf statbuf;
  gint64 size = 0;
  gint64 deadline;
  st.loop = g_main_loop_new (NULL, FALSE);
  st.error = g_string_new (NULL);
  st.notice = g_string_new (NULL);
  sl_engine_set_callbacks (engine, on_state, on_error, on_notice, &st);

  path = g_build_filename (g_get_tmp_dir (), "sl-test-record.flv", NULL);
  g_remove (path);

  sl_engine_request_init (&req);
  req.mode = SL_ENGINE_MODE_TEST;
  req.source = SL_SOURCE_TEST;
  req.width = 360;
  req.height = 640;
  req.fps = 30;
  req.bitrate_kbps = 800;
  req.encoder_id = g_strdup (encoder_id);
  req.test_output = g_strdup (path);

  g_assert_true (sl_engine_start (engine, &req, &error));
  g_assert_no_error (error);
  g_assert_cmpint (sl_engine_get_state (engine), ==, SL_ENGINE_STARTING);

  /* Wait for the pipeline to reach TEST (playing) state. */
  deadline = g_get_monotonic_time () + 10 * G_USEC_PER_SEC;
  while (!st.saw_state[SL_ENGINE_TEST] && !st.done && g_get_monotonic_time () < deadline) {
    g_main_context_iteration (NULL, FALSE);
    g_usleep (10 * 1000);
  }
  g_assert_false (st.done);
  g_assert_true (st.saw_state[SL_ENGINE_TEST]);

  {
    gint64 stop_at = g_get_monotonic_time () + (gint64) seconds * G_USEC_PER_SEC;

    while (g_get_monotonic_time () < stop_at) {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (10 * 1000);
    }
  }

  sl_engine_stop (engine);
  g_assert_cmpint (sl_engine_get_state (engine), ==, SL_ENGINE_IDLE);
  g_assert_true (st.saw_state[SL_ENGINE_IDLE]);

  if (g_stat (path, &statbuf) == 0)
    size = statbuf.st_size;
  g_assert_true (size > 1000);

  sl_engine_request_clear (&req);
  sl_engine_free (engine);
  g_string_free (st.error, TRUE);
  g_string_free (st.notice, TRUE);
  g_main_loop_unref (st.loop);
  g_remove (path);
  return size;
}

static void
test_gst_init_and_encoders (void)
{
  g_autoptr (GError) error = NULL;
  SlSystemInfo *info;

  g_assert_true (sl_gst_init (&error));
  info = sl_system_info_new ();
  g_assert_true (info->gst_ready);
  g_assert_nonnull (info->gst_version);
  g_assert_cmpuint (info->encoders->len, >, 0);
  g_assert_nonnull (sl_aac_encoder_element ());
  g_assert_cmpint (sl_process_rss_kb (), >, 0);
  g_assert_cmpint (sl_system_total_ram_kb (), >, 0);
  sl_system_info_free (info);
}

static void
test_local_recording (void)
{
  gint64 size = run_test_recording ("x264", 2);

  g_assert_cmpint (size, >, 10000);
}

static void
test_local_recording_auto (void)
{
  gint64 size = run_test_recording ("auto", 2);

  g_assert_cmpint (size, >, 10000);
}

static void
test_pipeline_cycles (void)
{
  /* Start and stop repeatedly: catches leaks of the preview sink ref and fd. */
  for (int i = 0; i < 2; i++)
    g_assert_cmpint (run_test_recording ("x264", 1), >, 1000);
}

static void
test_stream_key_not_in_error (void)
{
  const char *secret = "SECRETKEY-9f3a7c";
  g_autoptr (GError) error = NULL;
  SlEngineRequest req;
  SlEngine *engine = sl_engine_new ();
  RunState st = {0};
  gint64 deadline;

  st.loop = g_main_loop_new (NULL, FALSE);
  st.error = g_string_new (NULL);
  st.notice = g_string_new (NULL);
  sl_engine_set_callbacks (engine, on_state, on_error, on_notice, &st);

  sl_engine_request_init (&req);
  req.mode = SL_ENGINE_MODE_LIVE;
  req.source = SL_SOURCE_TEST;
  req.width = 360;
  req.height = 640;
  req.fps = 30;
  req.bitrate_kbps = 800;
  req.encoder_id = g_strdup ("x264");
  req.rtmp_url = g_strdup_printf ("rtmp://127.0.0.1:1/live/%s", secret);

  g_assert_true (sl_engine_start (engine, &req, &error));

  deadline = g_get_monotonic_time () + 12 * G_USEC_PER_SEC;
  while (!st.done && g_get_monotonic_time () < deadline) {
    g_main_context_iteration (NULL, FALSE);
    g_usleep (10 * 1000);
  }
  g_assert_true (st.done);
  g_assert_cmpuint (st.error->len, >, 0);
  g_assert_null (strstr (st.error->str, secret));
  g_assert_null (strstr (st.error->str, "127.0.0.1:1"));

  sl_engine_stop (engine);
  sl_engine_request_clear (&req);
  sl_engine_free (engine);
  g_string_free (st.error, TRUE);
  g_string_free (st.notice, TRUE);
  g_main_loop_unref (st.loop);
}

static void
test_portal_request_plumbing (void)
{
  g_autoptr (GError) error = NULL;
  SlEngineRequest req;
  SlEngine *engine = sl_engine_new ();
  gboolean ok;
  int fd;

  g_assert_true (sl_gst_init (&error));
  g_assert_no_error (error);

  /* Force the Wayland branch without touching the display server. */
  g_setenv ("XDG_SESSION_TYPE", "wayland", TRUE);
  g_setenv ("WAYLAND_DISPLAY", "wayland-test", TRUE);

  sl_engine_request_init (&req);
  req.mode = SL_ENGINE_MODE_PREVIEW;
  req.source = SL_SOURCE_SCREEN;
  req.width = 360;
  req.height = 640;
  req.fps = 30;
  req.parent_window = g_strdup ("");

  fd = open ("/dev/null", O_RDONLY | O_CLOEXEC);
  g_assert_cmpint (fd, >=, 0);
  req.portal_fd = fd;
  req.portal_node = 4242;

  /* No preview sink: build_video_source must accept the portal fd and the
   * build then fails later on the missing sink, before PLAYING starts. */
  ok = sl_engine_start (engine, &req, &error);
  g_assert_false (ok);
  g_assert_nonnull (error);
  g_assert_null (strstr (error->message, "membutuhkan izin portal"));
  g_assert_nonnull (strstr (error->message, "Sink preview belum tersedia"));

  /* The engine took ownership of the portal fd and must have closed it. */
  g_assert_cmpint (fcntl (fd, F_GETFD), ==, -1);
  g_assert_cmpint (errno, ==, EBADF);

  /* Also verify portal_serial != 0 with portal_node == 0 is accepted. */
  fd = open ("/dev/null", O_RDONLY | O_CLOEXEC);
  g_assert_cmpint (fd, >=, 0);
  req.portal_fd = fd;
  req.portal_node = 0;
  req.portal_serial = 98765;

  ok = sl_engine_start (engine, &req, &error);
  g_assert_false (ok);
  g_assert_nonnull (error);
  g_assert_null (strstr (error->message, "membutuhkan izin portal"));
  g_assert_nonnull (strstr (error->message, "Sink preview belum tersedia"));
  g_clear_error (&error);

  g_assert_cmpint (fcntl (fd, F_GETFD), ==, -1);
  g_assert_cmpint (errno, ==, EBADF);

  sl_engine_request_clear (&req);
  sl_engine_free (engine);
}

static void
test_idle_stats_silence (void)
{
  SlEngine *engine = sl_engine_new ();
  SlEngineStats stats;

  sl_engine_sample_stats (engine, &stats);
  g_assert_cmpfloat (stats.mic_db, <=, -89.0);
  g_assert_cmpfloat (stats.desktop_db, <=, -89.0);
  g_assert_cmpfloat (stats.master_db, <=, -89.0);

  sl_engine_free (engine);
}

static void
test_start_reports_sync_bus_error (void)
{
  g_autoptr (GError) error = NULL;
  SlEngineRequest req;
  SlEngine *engine = sl_engine_new ();
  GstElement *sink;
  GstObject *parent;
  gboolean ok;

  g_assert_true (sl_gst_init (&error));
  g_assert_no_error (error);

  sink = gst_element_factory_make ("fakesink", "test-preview-sink");
  g_assert_nonnull (sink);
  gst_object_ref_sink (sink);
  sl_engine_set_preview_sink (engine, sink);

  sl_engine_request_init (&req);
  req.mode = SL_ENGINE_MODE_TEST;
  req.source = SL_SOURCE_TEST;
  req.width = 360;
  req.height = 640;
  req.fps = 30;
  req.bitrate_kbps = 800;
  req.encoder_id = g_strdup ("x264");
  req.test_output = g_strdup ("/nonexistent-seaavey-live-dir/test.flv");

  ok = sl_engine_start (engine, &req, &error);
  g_assert_false (ok);
  g_assert_nonnull (error);
  g_assert_nonnull (strstr (error->message, "Pipeline gagal:"));
  g_clear_error (&error);

  parent = gst_element_get_parent (sink);
  g_assert_null (parent);
  g_assert_cmpint (sl_engine_get_state (engine), ==, SL_ENGINE_IDLE);

  /* Verify preview_sink is cleanly reusable after synchronous start failure. */
  sl_engine_request_clear (&req);
  sl_engine_request_init (&req);
  req.mode = SL_ENGINE_MODE_PREVIEW;
  req.source = SL_SOURCE_TEST;
  req.width = 360;
  req.height = 640;
  req.fps = 30;

  ok = sl_engine_start (engine, &req, &error);
  g_assert_true (ok);
  g_assert_no_error (error);

  sl_engine_stop (engine);
  parent = gst_element_get_parent (sink);
  g_assert_null (parent);
  g_assert_cmpint (sl_engine_get_state (engine), ==, SL_ENGINE_IDLE);

  sl_engine_request_clear (&req);
  sl_engine_free (engine);
  gst_object_unref (sink);
}

static void
test_preview_letterbox_aspect (void)
{
  g_autoptr (GError) error = NULL;
  SlEngineRequest req;
  SlEngine *engine = sl_engine_new ();
  GstElement *sink;
  GstSample *sample = NULL;
  GstCaps *caps;
  const GstStructure *st;
  GstObject *parent;
  GstIterator *it;
  GValue item = G_VALUE_INIT;
  gint w = 0, h = 0, par_num = 0, par_den = 0;
  gboolean saw_vrate_par = FALSE;
  gboolean saw_vcs_borders = FALSE;
  gboolean ok;

  g_assert_true (sl_gst_init (&error));
  g_assert_no_error (error);

  sink = gst_element_factory_make ("appsink", "test-preview-appsink");
  g_assert_nonnull (sink);
  g_object_set (sink, "sync", FALSE, NULL);
  gst_object_ref_sink (sink);
  sl_engine_set_preview_sink (engine, sink);

  sl_engine_request_init (&req);
  req.mode = SL_ENGINE_MODE_PREVIEW;
  req.source = SL_SOURCE_TEST;
  req.width = 1080;
  req.height = 1920;
  req.fps = 30;
  req.fit_crop = FALSE;

  ok = sl_engine_start (engine, &req, &error);
  g_assert_true (ok);
  g_assert_no_error (error);

  g_signal_emit_by_name (sink, "try-pull-sample", (guint64) (5 * GST_SECOND), &sample);
  g_assert_nonnull (sample);

  caps = gst_sample_get_caps (sample);
  g_assert_nonnull (caps);
  st = gst_caps_get_structure (caps, 0);
  g_assert_true (gst_structure_get_int (st, "width", &w));
  g_assert_true (gst_structure_get_int (st, "height", &h));
  g_assert_true (gst_structure_get_fraction (st, "pixel-aspect-ratio", &par_num, &par_den));
  g_assert_cmpint (w, ==, 432);
  g_assert_cmpint (h, ==, 768);
  g_assert_cmpint (par_num, ==, 1);
  g_assert_cmpint (par_den, ==, 1);

  parent = gst_element_get_parent (sink);
  g_assert_nonnull (parent);
  it = gst_bin_iterate_elements (GST_BIN (parent));
  while (gst_iterator_next (it, &item) == GST_ITERATOR_OK) {
    GstElement *el = GST_ELEMENT (g_value_get_object (&item));
    GstElementFactory *fac = gst_element_get_factory (el);
    const char *fname = fac ? gst_plugin_feature_get_name (GST_PLUGIN_FEATURE (fac)) : NULL;

    if (g_strcmp0 (fname, "videorate") == 0) {
      GstPad *src_pad = gst_element_get_static_pad (el, "src");
      GstPad *peer = src_pad ? gst_pad_get_peer (src_pad) : NULL;
      GstObject *caps_el = peer ? gst_pad_get_parent (peer) : NULL;
      GstCaps *fcaps = NULL;
      gint vpar_num = 0, vpar_den = 0;

      g_assert_nonnull (caps_el);
      g_object_get (caps_el, "caps", &fcaps, NULL);
      g_assert_nonnull (fcaps);
      g_assert_true (gst_structure_get_fraction (gst_caps_get_structure (fcaps, 0),
                                                 "pixel-aspect-ratio", &vpar_num, &vpar_den));
      g_assert_cmpint (vpar_num, ==, 1);
      g_assert_cmpint (vpar_den, ==, 1);
      saw_vrate_par = TRUE;

      gst_caps_unref (fcaps);
      g_clear_object (&caps_el);
      g_clear_object (&peer);
      g_clear_object (&src_pad);
    } else if (g_strcmp0 (fname, "videoconvertscale") == 0) {
      gboolean borders = FALSE;

      g_object_get (el, "add-borders", &borders, NULL);
      g_assert_true (borders);
      saw_vcs_borders = TRUE;
    }

    g_value_unset (&item);
  }
  gst_iterator_free (it);
  gst_object_unref (parent);

  g_assert_true (saw_vrate_par);
  g_assert_true (saw_vcs_borders);

  gst_sample_unref (sample);
  sl_engine_stop (engine);
  parent = gst_element_get_parent (sink);
  g_assert_null (parent);

  /* Switch to 16:9 landscape and verify dynamic preview sizing reuses preview_sink cleanly. */
  req.width = 1920;
  req.height = 1080;
  req.fps = 30;
  req.fit_crop = FALSE;

  ok = sl_engine_start (engine, &req, &error);
  g_assert_true (ok);
  g_assert_no_error (error);

  sample = NULL;
  g_signal_emit_by_name (sink, "try-pull-sample", (guint64) (5 * GST_SECOND), &sample);
  g_assert_nonnull (sample);

  caps = gst_sample_get_caps (sample);
  g_assert_nonnull (caps);
  st = gst_caps_get_structure (caps, 0);
  w = h = par_num = par_den = 0;
  g_assert_true (gst_structure_get_int (st, "width", &w));
  g_assert_true (gst_structure_get_int (st, "height", &h));
  g_assert_true (gst_structure_get_fraction (st, "pixel-aspect-ratio", &par_num, &par_den));
  g_assert_cmpint (w, ==, 768);
  g_assert_cmpint (h, ==, 432);
  g_assert_cmpint (par_num, ==, 1);
  g_assert_cmpint (par_den, ==, 1);

  gst_sample_unref (sample);
  sl_engine_stop (engine);
  parent = gst_element_get_parent (sink);
  g_assert_null (parent);

  sl_engine_request_clear (&req);
  sl_engine_free (engine);
  gst_object_unref (sink);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/gst/init", test_gst_init_and_encoders);
  g_test_add_func ("/engine/record/x264", test_local_recording);
  g_test_add_func ("/engine/record/auto", test_local_recording_auto);
  g_test_add_func ("/engine/cycles", test_pipeline_cycles);
  g_test_add_func ("/engine/secret", test_stream_key_not_in_error);
  g_test_add_func ("/engine/portal-request", test_portal_request_plumbing);
  g_test_add_func ("/engine/idle-stats", test_idle_stats_silence);
  g_test_add_func ("/engine/start-sync-error", test_start_reports_sync_bus_error);
  g_test_add_func ("/engine/preview-letterbox", test_preview_letterbox_aspect);

  return g_test_run ();
}
