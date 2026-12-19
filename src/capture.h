#pragma once

#include <gio/gio.h>
#include <glib.h>

#include "config.h"

/* ---- Webcam devices (V4L2 via GStreamer device monitor) ----------- */

typedef struct {
  char *path;  /* e.g. /dev/video0 */
  char *label; /* human readable */
} SlWebcamDevice;

typedef struct {
  int width;
  int height;
  double fps;
  gboolean mjpeg;
} SlWebcamMode;

GPtrArray *sl_webcam_list_devices (void);
void sl_webcam_device_free (gpointer device);
void sl_webcam_mode_free (gpointer mode);
GPtrArray *sl_webcam_list_modes (const char *path);

/* ---- X11 window list ------------------------------------------------ */

typedef struct {
  unsigned long xid;
  char *title;
  int width;
  int height;
} SlWindowInfo;

GPtrArray *sl_x11_list_windows (void);
void sl_window_info_free (gpointer info);

/* ---- Session -------------------------------------------------------- */

gboolean sl_session_is_wayland (void);

/* ---- XDG Desktop Portal ScreenCast ---------------------------------- */

typedef struct _SlPortal SlPortal;
typedef void (*SlPortalReadyFunc) (SlPortal *portal, int pw_fd, guint32 node_id,
                                   GError *error, gpointer user_data);

SlPortal *sl_portal_new (GDBusConnection *bus);
void sl_portal_start (SlPortal *portal, SlSourceType type, const char *parent_window,
                      SlPortalReadyFunc callback, gpointer user_data);
/* Open a fresh PipeWire remote fd for an already started session (no prompt). */
void sl_portal_reopen_remote (SlPortal *portal, SlPortalReadyFunc callback, gpointer user_data);
gboolean sl_portal_has_session (SlPortal *portal);
guint32 sl_portal_get_node (SlPortal *portal);
guint64 sl_portal_get_serial (SlPortal *portal);
void sl_portal_cancel (SlPortal *portal);
void sl_portal_free (SlPortal *portal);
