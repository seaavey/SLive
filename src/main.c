#include "application.h"
#include "selftest.h"
#include "version.h"

#include <stdio.h>
#include <string.h>

static void
print_usage (const char *argv0)
{
  printf ("Seaavey LIVE %s\n"
          "Streaming TikTok LIVE native untuk Linux (GTK4 + GStreamer).\n\n"
          "Pemakaian:\n"
          "  %s                    Menjalankan aplikasi\n"
          "  %s --version          Menampilkan versi\n"
          "  %s --help             Menampilkan bantuan ini\n\n"
          "Mode tes lokal tanpa jendela:\n"
          "  %s --test-record FILE [--duration DETIK] [--width W] [--height H]\n"
          "     [--fps N] [--bitrate KBPS] [--encoder ID] [--quiet]\n",
          argv0, argv0, argv0, argv0, argv0);
}

int
main (int argc, char **argv)
{
  const char *test_output = NULL;
  int test_seconds = 30;
  int width = 720, height = 1280, fps = 30, bitrate = 2500;
  const char *encoder = NULL;
  gboolean quiet = FALSE;

  for (int i = 1; i < argc; i++) {
    const char *arg = argv[i];

    if (strcmp (arg, "--version") == 0) {
      printf ("Seaavey LIVE %s\n", SL_VERSION);
      return 0;
    }
    if (strcmp (arg, "--help") == 0) {
      print_usage (argv[0]);
      return 0;
    }
    if (strcmp (arg, "--test-record") == 0 && i + 1 < argc) {
      test_output = argv[++i];
    } else if (strcmp (arg, "--duration") == 0 && i + 1 < argc) {
      test_seconds = atoi (argv[++i]);
    } else if (strcmp (arg, "--width") == 0 && i + 1 < argc) {
      width = atoi (argv[++i]);
    } else if (strcmp (arg, "--height") == 0 && i + 1 < argc) {
      height = atoi (argv[++i]);
    } else if (strcmp (arg, "--fps") == 0 && i + 1 < argc) {
      fps = atoi (argv[++i]);
    } else if (strcmp (arg, "--bitrate") == 0 && i + 1 < argc) {
      bitrate = atoi (argv[++i]);
    } else if (strcmp (arg, "--encoder") == 0 && i + 1 < argc) {
      encoder = argv[++i];
    } else if (strcmp (arg, "--quiet") == 0) {
      quiet = TRUE;
    }
  }

  if (test_output) {
    SlSelfTestOptions options = {0};

    options.output = test_output;
    options.seconds = test_seconds;
    options.width = width;
    options.height = height;
    options.fps = fps;
    options.bitrate_kbps = bitrate;
    options.encoder_id = encoder;
    options.quiet = quiet;
    return sl_selftest_run (&options);
  }

  g_autoptr (GtkApplication) app = sl_application_new ();
  int status = g_application_run (G_APPLICATION (app), argc, argv);
  return status;
}
