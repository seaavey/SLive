#include "audio.h"

#include <string.h>

#include <pulse/pulseaudio.h>

void
sl_audio_device_free (gpointer device)
{
  SlAudioDevice *dev = device;

  if (!dev)
    return;
  g_free (dev->name);
  g_free (dev->description);
  g_free (dev);
}

typedef struct {
  GPtrArray *devices;
  char *default_source;
  char *default_sink;
  GMainLoop *loop;
  pa_context *context;
  gboolean failed;
  gboolean list_done;
  int pending;
} AudioQuery;

static void
query_done (AudioQuery *query)
{
  if (query->loop && g_main_loop_is_running (query->loop))
    g_main_loop_quit (query->loop);
}

static void
on_source_info (pa_context *c, const pa_source_info *info, int eol, void *userdata)
{
  AudioQuery *query = userdata;

  (void) c;
  if (eol < 0) {
    query->failed = TRUE;
    query_done (query);
    return;
  }
  if (eol > 0) {
    query->list_done = TRUE;
    query->pending--;
    if (query->pending <= 0)
      query_done (query);
    return;
  }

  SlAudioDevice *dev = g_new0 (SlAudioDevice, 1);
  dev->name = g_strdup (info->name);
  dev->description = g_strdup (
      info->description && *info->description ? info->description : info->name);
  dev->is_monitor = info->monitor_of_sink != PA_INVALID_INDEX;
  dev->is_default = query->default_source && strcmp (query->default_source, info->name) == 0;
  g_ptr_array_add (query->devices, dev);
}

static void
on_server_info (pa_context *c, const pa_server_info *info, void *userdata)
{
  AudioQuery *query = userdata;

  (void) c;
  if (info) {
    g_free (query->default_source);
    g_free (query->default_sink);
    query->default_source = g_strdup (info->default_source_name);
    query->default_sink = g_strdup (info->default_sink_name);
  }
  query->pending--;
  if (query->pending <= 0 && query->list_done)
    query_done (query);
}

static void
on_context_state (pa_context *c, void *userdata)
{
  AudioQuery *query = userdata;
  pa_context_state_t state = pa_context_get_state (c);

  if (state == PA_CONTEXT_READY) {
    pa_operation *op;

    query->pending = 2;
    op = pa_context_get_source_info_list (c, on_source_info, query);
    if (op)
      pa_operation_unref (op);
    else
      query->list_done = TRUE;

    op = pa_context_get_server_info (c, on_server_info, query);
    if (op)
      pa_operation_unref (op);
    else if (query->list_done)
      query_done (query);

    return;
  }

  if (state == PA_CONTEXT_FAILED || state == PA_CONTEXT_TERMINATED) {
    query->failed = TRUE;
    query_done (query);
  }
}

GPtrArray *
sl_audio_list_sources (void)
{
  GPtrArray *devices = g_ptr_array_new_with_free_func (sl_audio_device_free);
  AudioQuery query = {0};
  pa_mainloop *ml = pa_mainloop_new ();
  pa_mainloop_api *api;
  pa_context *ctx;
  g_autoptr (GError) error = NULL;

  if (!ml)
    return devices;

  api = pa_mainloop_get_api (ml);
  ctx = pa_context_new (api, "seaavey-live");
  if (!ctx) {
    pa_mainloop_free (ml);
    return devices;
  }

  query.devices = devices;
  query.context = ctx;
  pa_context_set_state_callback (ctx, on_context_state, &query);

  if (pa_context_connect (ctx, NULL, PA_CONTEXT_NOFLAGS, NULL) < 0) {
    pa_context_unref (ctx);
    pa_mainloop_free (ml);
    return devices;
  }

  /* Bounded loop: never hang the caller on a stuck audio server. */
  {
    gint64 deadline = g_get_monotonic_time () + 2 * G_USEC_PER_SEC;

    while (!query.failed) {
      pa_context_state_t state = pa_context_get_state (ctx);

      if (pa_mainloop_iterate (ml, 0, NULL) < 0)
        break;
      if (state == PA_CONTEXT_READY && query.pending == 0 && query.list_done)
        break;
      if (g_get_monotonic_time () > deadline)
        break;
      g_usleep (G_USEC_PER_SEC / 200);
    }
  }

  /* Give server_info a short moment if the source list finished first. */
  if (query.default_source == NULL) {
    gint64 deadline = g_get_monotonic_time () + 150 * 1000;
    while (g_get_monotonic_time () < deadline) {
      if (pa_mainloop_iterate (ml, 0, NULL) < 0)
        break;
      if (query.default_source && query.default_sink)
        break;
      g_usleep (G_USEC_PER_SEC / 1000);
    }
    /* Re-evaluate default flags now that defaults are known. */
    for (guint i = 0; i < devices->len; i++) {
      SlAudioDevice *dev = g_ptr_array_index (devices, i);
      if (!dev->is_default && query.default_source &&
          strcmp (dev->name, query.default_source) == 0)
        dev->is_default = TRUE;
    }
  }

  pa_context_disconnect (ctx);
  pa_context_unref (ctx);
  pa_mainloop_free (ml);
  g_free (query.default_source);
  g_free (query.default_sink);
  (void) error;

  return devices;
}

GPtrArray *
sl_audio_list_mics (void)
{
  GPtrArray *all = sl_audio_list_sources ();
  GPtrArray *mics = g_ptr_array_new_with_free_func (sl_audio_device_free);

  for (guint i = 0; i < all->len; i++) {
    SlAudioDevice *dev = g_ptr_array_index (all, i);
    if (dev->is_monitor)
      continue;
    g_ptr_array_add (mics, dev);
    g_ptr_array_index (all, i) = NULL;
  }
  g_ptr_array_free (all, TRUE);
  return mics;
}

GPtrArray *
sl_audio_list_desktop (void)
{
  GPtrArray *all = sl_audio_list_sources ();
  GPtrArray *desktop = g_ptr_array_new_with_free_func (sl_audio_device_free);

  for (guint i = 0; i < all->len; i++) {
    SlAudioDevice *dev = g_ptr_array_index (all, i);
    if (!dev->is_monitor)
      continue;
    g_ptr_array_add (desktop, dev);
    g_ptr_array_index (all, i) = NULL;
  }
  g_ptr_array_free (all, TRUE);
  return desktop;
}

char *
sl_audio_default_source (void)
{
  GPtrArray *mics = sl_audio_list_mics ();
  char *result = NULL;

  for (guint i = 0; i < mics->len; i++) {
    SlAudioDevice *dev = g_ptr_array_index (mics, i);
    if (dev->is_default) {
      result = g_strdup (dev->name);
      break;
    }
  }
  if (!result && mics->len > 0)
    result = g_strdup (((SlAudioDevice *) g_ptr_array_index (mics, 0))->name);

  g_ptr_array_free (mics, TRUE);
  return result;
}

char *
sl_audio_default_monitor (void)
{
  GPtrArray *desktop = sl_audio_list_desktop ();
  char *result = NULL;

  for (guint i = 0; i < desktop->len; i++) {
    SlAudioDevice *dev = g_ptr_array_index (desktop, i);
    if (dev->is_default) {
      result = g_strdup (dev->name);
      break;
    }
  }
  if (!result && desktop->len > 0)
    result = g_strdup (((SlAudioDevice *) g_ptr_array_index (desktop, 0))->name);

  g_ptr_array_free (desktop, TRUE);
  return result;
}

gboolean
sl_audio_server_available (void)
{
  pa_mainloop *ml = pa_mainloop_new ();
  pa_context *ctx;
  gboolean ok = FALSE;

  if (!ml)
    return FALSE;
  ctx = pa_context_new (pa_mainloop_get_api (ml), "seaavey-live-probe");
  if (!ctx) {
    pa_mainloop_free (ml);
    return FALSE;
  }
  if (pa_context_connect (ctx, NULL, PA_CONTEXT_NOFLAGS, NULL) >= 0) {
    gint64 deadline = g_get_monotonic_time () + G_USEC_PER_SEC;

    while (g_get_monotonic_time () < deadline) {
      pa_context_state_t state = pa_context_get_state (ctx);
      if (state == PA_CONTEXT_READY) {
        ok = TRUE;
        break;
      }
      if (state == PA_CONTEXT_FAILED || state == PA_CONTEXT_TERMINATED)
        break;
      if (pa_mainloop_iterate (ml, 0, NULL) < 0)
        break;
      g_usleep (G_USEC_PER_SEC / 200);
    }
    pa_context_disconnect (ctx);
  }
  pa_context_unref (ctx);
  pa_mainloop_free (ml);
  return ok;
}
