#pragma once

#include <gtk/gtk.h>

#include "system_info.h"

/* Creates the application and its main window. The system info object is
 * owned by the window from then on. */
GtkApplication *sl_application_new (void);
