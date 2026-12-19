#pragma once

#include <gtk/gtk.h>
#include <gst/gst.h>

typedef struct _SlPreview SlPreview;

/* Preview widget backed by gtk4paintablesink, rendered natively by GTK4. */
SlPreview *sl_preview_new (void);
GtkWidget *sl_preview_get_widget (SlPreview *preview);
GstElement *sl_preview_get_sink (SlPreview *preview);

/* Creates the sink and binds its paintable to the picture widget. */
gboolean sl_preview_attach_sink (SlPreview *preview, GError **error);

/* The window is going away: clear the picture's paintable while it is still
 * alive. The sink itself stays alive until sl_preview_detach_sink() is called
 * after the streaming engine has released it. */
void sl_preview_release_widget (SlPreview *preview);

/* Drops the sink reference. The sink must not be inside a live pipeline. */
void sl_preview_detach_sink (SlPreview *preview);

void sl_preview_free (SlPreview *preview);
