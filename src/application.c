#include "application.h"

#include "slres.h"
#include "system_info.h"
#include "window.h"

#include <string.h>

typedef struct {
  GtkApplication *app;
  SlWindow *window;
} SlApp;

static void
on_activate (GApplication *application, gpointer user_data)
{
  SlApp *state = user_data;

  (void) application;
  if (state->window) {
    GtkWindow *win = sl_window_get_gtk_window (state->window);

    if (win)
      gtk_window_present (win);
    return;
  }

  SlSystemInfo *sysinfo = sl_system_info_new ();

  state->window = sl_window_new (GTK_APPLICATION (state->app), sysinfo);
  if (!state->window) {
    sl_system_info_free (sysinfo);
    return;
  }
  {
    GtkWindow *win = sl_window_get_gtk_window (state->window);

    if (win)
      gtk_window_present (win);
  }
}

static void
on_startup (GApplication *application, gpointer user_data)
{
  GtkSettings *settings = gtk_settings_get_default ();
  GtkCssProvider *provider = gtk_css_provider_new ();
  GResource *res = sl_res_get_resource ();
  GBytes *bytes;

  (void) application;
  (void) user_data;

  if (settings)
    g_object_set (settings, "gtk-interface-color-scheme", 2 /* dark */, NULL);

  if (!gdk_display_get_default ()) {
    g_object_unref (provider);
    return;
  }

  bytes = g_resource_lookup_data (res, "/id/seaavey/Live/style.css", G_RESOURCE_LOOKUP_FLAGS_NONE,
                                  NULL);
  if (bytes) {
    gtk_css_provider_load_from_bytes (provider, bytes);
    g_bytes_unref (bytes);
    gtk_style_context_add_provider_for_display (gdk_display_get_default (), GTK_STYLE_PROVIDER (provider),
                                                GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  }
  g_object_unref (provider);
}

static void
on_shutdown (GApplication *application, gpointer user_data)
{
  SlApp *state = user_data;

  (void) application;
  if (state->window) {
    sl_window_free (state->window);
    state->window = NULL;
  }
}

GtkApplication *
sl_application_new (void)
{
  SlApp *state = g_new0 (SlApp, 1);
  GtkApplication *app = gtk_application_new ("id.seaavey.Live", G_APPLICATION_DEFAULT_FLAGS);

  state->app = app;

  g_signal_connect (app, "startup", G_CALLBACK (on_startup), state);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), state);
  g_signal_connect (app, "shutdown", G_CALLBACK (on_shutdown), state);
  return app;
}
