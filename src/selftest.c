#include "selftest.h"

#include "stream.h"
#include "system_info.h"

#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef struct {
  GMainLoop *loop;
  SlEngine *engine;
  GString *error;
  gboolean started;
  gboolean failed;
  gboolean saw_live;
  guint64 bytes_at_start;
} SelfTestState;

static void
st_state_cb (SlEngine *engine, SlEngineState state, gpointer user_data)
{
  SelfTestState *st = user_data;

  (void) engine;
  if (state == SL_ENGINE_TEST)
    st->saw_live = TRUE;
}

static void
st_error_cb (SlEngine *engine, const char *message, gpointer user_data)
{
  SelfTestState *st = user_data;

  (void) engine;
  if (st->error->len)
    g_string_append (st->error, " | ");
  g_string_append (st->error, message ? message : "?");
  st->failed = TRUE;
  g_main_loop_quit (st->loop);
}

static void
st_notice_cb (SlEngine *engine, const char *message, gpointer user_data)
{
  SelfTestState *st = user_data;

  (void) engine;
  if (!st->failed && message)
    g_printerr ("catatan: %s\n", message);
}

int
sl_selftest_run (const SlSelfTestOptions *opt)
{
  g_autoptr (GError) error = NULL;
  SlEngineRequest req;
  SlEngine *engine;
  SelfTestState st = {0};
  int seconds = opt->seconds > 0 ? opt->seconds : 30;
  gint64 start, deadline;
  gint64 last_print = 0;
  gboolean ok;
  int exit_code = 1;

  if (!sl_gst_init (&error)) {
    g_printerr ("GStreamer gagal diinisialisasi: %s\n", error ? error->message : "?");
    return 1;
  }

  st.loop = g_main_loop_new (NULL, FALSE);
  st.error = g_string_new (NULL);
  engine = sl_engine_new ();
  st.engine = engine;
  sl_engine_set_callbacks (engine, st_state_cb, st_error_cb, st_notice_cb, &st);

  sl_engine_request_init (&req);
  req.mode = SL_ENGINE_MODE_TEST;
  req.source = SL_SOURCE_TEST;
  req.width = opt->width > 0 ? opt->width : 720;
  req.height = opt->height > 0 ? opt->height : 1280;
  req.fps = opt->fps > 0 ? opt->fps : 30;
  req.bitrate_kbps = opt->bitrate_kbps > 0 ? opt->bitrate_kbps : 2500;
  req.fit_crop = FALSE;
  req.encoder_id = g_strdup (opt->encoder_id);
  req.test_output = g_strdup (opt->output);

  ok = sl_engine_start (engine, &req, &error);
  if (!ok) {
    g_printerr ("Pipeline gagal dimulai: %s\n", error ? error->message : "?");
    goto out;
  }

  start = g_get_monotonic_time ();
  deadline = start + (gint64) seconds * G_USEC_PER_SEC;

  /* Watch for the pipeline reaching TEST state first. */
  for (int i = 0; i < 100 && !st.saw_live && !st.failed; i++) {
    g_main_context_iteration (NULL, FALSE);
    g_usleep (20 * 1000);
  }
  if (st.failed)
    goto stop;

  while (!st.failed) {
    gint64 now = g_get_monotonic_time ();

    g_main_context_iteration (NULL, FALSE);
    if (now >= deadline)
      break;
    if (now - last_print >= G_USEC_PER_SEC) {
      SlEngineStats stats;

      sl_engine_sample_stats (engine, &stats);
      if (!opt->quiet) {
        printf ("t=%4.0fs fps=%2u kbps=%5u dropped=%llu rss=%lldMB cpu=%.1f%%\n",
                (double) (now - start) / G_USEC_PER_SEC, stats.fps, stats.kbps,
                (unsigned long long) stats.dropped, (long long) (sl_process_rss_kb () / 1024),
                sl_process_cpu_percent ());
        fflush (stdout);
      }
      last_print = now;
    }
    g_usleep (10 * 1000);
  }

stop:
  {
    SlEngineStats stats;
    GStatBuf stbuf;
    gint64 size = 0;

    sl_engine_sample_stats (engine, &stats);
    sl_engine_stop (engine);

    if (g_stat (opt->output, &stbuf) == 0) {
      size = stbuf.st_size;
    } else {
      size = 0;
    }
    if (!opt->quiet) {
      printf ("selesai: %d detik, file=%s, ukuran=%lld KB, dropped=%llu, encoder=%s\n", seconds,
              opt->output, (long long) (size / 1024), (unsigned long long) stats.dropped,
              stats.encoder_label[0] ? stats.encoder_label : "-");
    }
    if (!st.failed && size > 0)
      exit_code = 0;
    else if (!st.failed)
      g_printerr ("Berkas tes kosong atau tidak dibuat\n");
  }

  if (st.failed)
    g_printerr ("Gagal: %s\n", st.error->str);

out:
  sl_engine_request_clear (&req);
  sl_engine_free (engine);
  g_string_free (st.error, TRUE);
  g_main_loop_unref (st.loop);
  return exit_code;
}
