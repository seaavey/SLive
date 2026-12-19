#include "config.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

static void
test_config_defaults (void)
{
  SlConfig *cfg = sl_config_new ();

  g_assert_cmpstr (cfg->rtmp_url, ==, "");
  g_assert_cmpint (cfg->width, ==, 720);
  g_assert_cmpint (cfg->height, ==, 1280);
  g_assert_cmpint (cfg->fps, ==, 30);
  g_assert_cmpint (cfg->bitrate_kbps, ==, 2500);
  g_assert_false (cfg->fit_crop);

  sl_config_free (cfg);
}

static void
test_config_roundtrip (void)
{
  g_autofree char *dir = g_dir_make_tmp ("sl-config-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "config.ini", NULL);
  SlConfig *a = sl_config_new ();
  SlConfig *b = sl_config_new ();
  g_autoptr (GError) error = NULL;
  g_autofree char *contents = NULL;

  a->width = 1080;
  a->height = 1920;
  a->fps = 60;
  a->bitrate_kbps = 6000;
  a->mic_volume = 0.75;
  a->desktop_volume = 0.25;
  a->mic_mute = TRUE;
  a->fit_crop = TRUE;
  g_free (a->rtmp_url);
  a->rtmp_url = g_strdup ("rtmp://example.com/live");

  g_assert_true (sl_config_save (a, path, &error));
  g_assert_no_error (error);
  g_assert_true (g_file_get_contents (path, &contents, NULL, NULL));
  /* Stream key is never part of the config file. */
  g_assert_null (strstr (contents, "stream_key"));

  g_assert_true (sl_config_load (b, path, &error));
  g_assert_no_error (error);
  g_assert_cmpstr (b->rtmp_url, ==, "rtmp://example.com/live");
  g_assert_cmpint (b->width, ==, 1080);
  g_assert_cmpint (b->height, ==, 1920);
  g_assert_cmpint (b->fps, ==, 60);
  g_assert_cmpint (b->bitrate_kbps, ==, 6000);
  g_assert_cmpfloat_with_epsilon (b->mic_volume, 0.75, 0.0001);
  g_assert_cmpfloat_with_epsilon (b->desktop_volume, 0.25, 0.0001);
  g_assert_true (b->mic_mute);
  g_assert_true (b->fit_crop);

  sl_config_free (a);
  sl_config_free (b);
  g_remove (path);
  g_rmdir (dir);
}

static void
test_config_clamps_values (void)
{
  g_autofree char *dir = g_dir_make_tmp ("sl-config-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, "config.ini", NULL);
  SlConfig *cfg = sl_config_new ();
  g_autoptr (GError) error = NULL;
  const char *bad = "[video]\nwidth=99999\nheight=10\nfps=99\nbitrate_kbps=999999\n";

  g_file_set_contents (path, bad, -1, NULL);
  g_assert_true (sl_config_load (cfg, path, &error));
  g_assert_cmpint (cfg->width, ==, 2160);
  g_assert_cmpint (cfg->height, ==, 640);
  g_assert_cmpint (cfg->fps, ==, 60); /* clamped to max 60, which is a valid fps */
  g_assert_cmpint (cfg->bitrate_kbps, ==, 12000);

  /* A bad fps value falling in range is snapped to 30. */
  g_file_set_contents (path, "[video]\nfps=45\n", -1, NULL);
  g_assert_true (sl_config_load (cfg, path, &error));
  g_assert_cmpint (cfg->fps, ==, 30);

  sl_config_free (cfg);
  g_remove (path);
  g_rmdir (dir);
}

static void
test_rtmp_url_validation (void)
{
  g_autofree char *err = NULL;

  g_assert_true (sl_rtmp_url_valid ("rtmp://host.example.com/live", &err));
  g_assert_true (sl_rtmp_url_valid ("rtmps://host.example.com:443/live", &err));
  g_assert_true (sl_rtmp_url_valid ("rtmp://192.168.1.2/live/abc", &err));

  g_assert_false (sl_rtmp_url_valid ("", &err));
  g_assert_nonnull (err);
  g_clear_pointer (&err, g_free);
  g_assert_false (sl_rtmp_url_valid ("http://host/live", &err));
  g_clear_pointer (&err, g_free);
  g_assert_false (sl_rtmp_url_valid ("rtmp://", &err));
  g_clear_pointer (&err, g_free);
  g_assert_false (sl_rtmp_url_valid ("rtmp://host", &err));
  g_clear_pointer (&err, g_free);
  g_assert_false (sl_rtmp_url_valid ("rtmp://host/live with space", &err));
  g_clear_pointer (&err, g_free);
  g_assert_false (sl_rtmp_url_valid ("rtmp://host:99999/live", &err));
  g_clear_pointer (&err, g_free);
}

static void
test_stream_key_validation (void)
{
  g_autofree char *err = NULL;

  g_assert_true (sl_stream_key_valid ("abcd-1234_EFGH.test+1", &err));
  g_assert_false (sl_stream_key_valid ("", &err));
  g_clear_pointer (&err, g_free);
  g_assert_false (sl_stream_key_valid ("ab", &err));
  g_clear_pointer (&err, g_free);
  g_assert_false (sl_stream_key_valid ("bad key", &err));
  g_clear_pointer (&err, g_free);
  g_assert_false (sl_stream_key_valid ("bad/key", &err));
  g_clear_pointer (&err, g_free);
}

static void
test_masking_and_redaction (void)
{
  g_autofree char *masked = sl_mask_secret ("abcdefghijkl");
  g_autofree char *short_mask = sl_mask_secret ("abc");
  g_autofree char *redacted = sl_redact_text ("gagal ke rtmp://h/live/SECRET123 now", "SECRET123");

  g_assert_cmpstr (masked, ==, "abcd********");
  g_assert_cmpstr (short_mask, ==, "********");
  g_assert_null (strstr (redacted, "SECRET123"));
  g_assert_nonnull (strstr (redacted, "********"));
  {
    g_autofree char *empty_mask = sl_mask_secret ("");

    g_assert_cmpstr (empty_mask, ==, "(kosong)");
  }
}

static void
test_build_location (void)
{
  g_autofree char *a = sl_build_location ("rtmp://host/live", "KEY-1");
  g_autofree char *b = sl_build_location ("rtmp://host/live/", " KEY-1 ");
  g_autofree char *c = sl_build_location (" rtmp://host/live ", "KEY-1");

  g_assert_cmpstr (a, ==, "rtmp://host/live/KEY-1");
  g_assert_cmpstr (b, ==, "rtmp://host/live/KEY-1");
  g_assert_cmpstr (c, ==, "rtmp://host/live/KEY-1");
  g_assert_null (sl_build_location (NULL, "x"));
}

static void
test_recommended_bitrate (void)
{
  g_assert_cmpint (sl_recommended_bitrate (720, 1280, 30), ==, 2500);
  g_assert_cmpint (sl_recommended_bitrate (1080, 1920, 30), ==, 4000);
  g_assert_cmpint (sl_recommended_bitrate (1280, 720, 30), ==, 2500);
  g_assert_cmpint (sl_recommended_bitrate (1920, 1080, 30), ==, 4000);
  g_assert_cmpint (sl_recommended_bitrate (720, 1280, 60), ==, 3700);
  g_assert_cmpint (sl_recommended_bitrate (720, 1280, 25), ==, 2100);
}

static void
test_source_names (void)
{
  g_assert_cmpstr (sl_source_type_name (SL_SOURCE_SCREEN), ==, "screen");
  g_assert_cmpint (sl_source_type_from_name ("window"), ==, SL_SOURCE_WINDOW);
  g_assert_cmpint (sl_source_type_from_name ("unknown"), ==, SL_SOURCE_WEBCAM);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);

  g_test_add_func ("/config/defaults", test_config_defaults);
  g_test_add_func ("/config/roundtrip", test_config_roundtrip);
  g_test_add_func ("/config/clamps", test_config_clamps_values);
  g_test_add_func ("/rtmp/url", test_rtmp_url_validation);
  g_test_add_func ("/rtmp/key", test_stream_key_validation);
  g_test_add_func ("/secret/mask", test_masking_and_redaction);
  g_test_add_func ("/rtmp/location", test_build_location);
  g_test_add_func ("/video/bitrate", test_recommended_bitrate);
  g_test_add_func ("/config/source", test_source_names);

  return g_test_run ();
}
