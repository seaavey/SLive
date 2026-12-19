#include "preview.h"

#include <string.h>

struct _SlPreview {
  GtkWidget *picture;
  GstElement *sink;
};

SlPreview *
sl_preview_new (void)
{
  SlPreview *preview = g_new0 (SlPreview, 1);

  preview->picture = gtk_picture_new ();
  gtk_picture_set_content_fit (GTK_PICTURE (preview->picture), GTK_CONTENT_FIT_CONTAIN);
  gtk_picture_set_can_shrink (GTK_PICTURE (preview->picture), TRUE);
  gtk_widget_set_hexpand (preview->picture, TRUE);
  gtk_widget_set_vexpand (preview->picture, TRUE);
  gtk_widget_add_css_class (preview->picture, "sl-picture");
  g_object_add_weak_pointer (G_OBJECT (preview->picture), (gpointer *) &preview->picture);
  return preview;
}

GtkWidget *
sl_preview_get_widget (SlPreview *preview)
{
  return preview ? preview->picture : NULL;
}

GstElement *
sl_preview_get_sink (SlPreview *preview)
{
  return preview ? preview->sink : NULL;
}

gboolean
sl_preview_attach_sink (SlPreview *preview, GError **error)
{
  GstElementFactory *factory;
  GObject *paintable = NULL;

  if (!preview) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Preview tidak valid");
    return FALSE;
  }
  if (preview->sink)
    return TRUE;

  factory = gst_element_factory_find ("gtk4paintablesink");
  if (!factory) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                 "Plugin gtk4paintablesink tidak ditemukan. Pasang gst-plugin-gtk4.");
    return FALSE;
  }
  gst_object_unref (factory);

  preview->sink = gst_element_factory_make ("gtk4paintablesink", "preview_sink");
  if (!preview->sink) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, "Gagal membuat gtk4paintablesink");
    return FALSE;
  }

  /* Keep latency low; the sink renders on GTK's frame clock. */
  g_object_set (preview->sink, "sync", TRUE, "async", TRUE,
                "max-lateness", (gint64) 30 * GST_MSECOND, NULL);
  gst_object_ref_sink (preview->sink);

  /* gtk4paintablesink exposes its rendered surface through the "paintable"
   * property as a GstGtk4Paintable, which implements GdkPaintable. */
  g_object_get (preview->sink, "paintable", &paintable, NULL);
  if (!paintable || !GDK_IS_PAINTABLE (paintable)) {
    g_clear_object (&paintable);
    gst_object_unref (preview->sink);
    preview->sink = NULL;
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                 "gtk4paintablesink tidak menghasilkan paintable");
    return FALSE;
  }

  if (preview->picture)
    gtk_picture_set_paintable (GTK_PICTURE (preview->picture), GDK_PAINTABLE (paintable));
  g_object_unref (paintable);
  return TRUE;
}

void
sl_preview_release_widget (SlPreview *preview)
{
  GtkWidget *picture;

  if (!preview || !preview->picture)
    return;
  picture = preview->picture;
  g_clear_weak_pointer (&preview->picture);
  gtk_picture_set_paintable (GTK_PICTURE (picture), NULL);
}

void
sl_preview_detach_sink (SlPreview *preview)
{
  if (!preview)
    return;
  g_clear_object (&preview->sink);
}

void
sl_preview_free (SlPreview *preview)
{
  if (!preview)
    return;
  g_clear_weak_pointer (&preview->picture);
  sl_preview_detach_sink (preview);
  g_free (preview);
}
