#pragma once

#include <gtk/gtk.h>

#include "capture.h"
#include "config.h"
#include "stream.h"
#include "system_info.h"

typedef struct _SlWindow SlWindow;

SlWindow *sl_window_new (GtkApplication *app, SlSystemInfo *sysinfo);
GtkWindow *sl_window_get_gtk_window (SlWindow *window);
gboolean sl_window_is_streaming (SlWindow *window);
void sl_window_free (SlWindow *window);
