#pragma once

#include <glib.h>

typedef struct {
  char *name;        /* PulseAudio/PipeWire source name */
  char *description; /* human readable */
  gboolean is_monitor;
  gboolean is_default;
} SlAudioDevice;

GPtrArray *sl_audio_list_sources (void);
GPtrArray *sl_audio_list_mics (void);
GPtrArray *sl_audio_list_desktop (void);
void sl_audio_device_free (gpointer device);

/* Returns the monitor source name of the default output, or NULL. */
char *sl_audio_default_monitor (void);
char *sl_audio_default_source (void);

gboolean sl_audio_server_available (void);
