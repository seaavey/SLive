#include "capture.h"

#include <string.h>
#include <unistd.h>

#include <gst/gst.h>
#include <gio/gunixfdlist.h>

#ifdef HAVE_X11
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#endif

#include "system_info.h"

/* --------------------------------------------------------------------- */
/* Webcam (V4L2)                                                         */
/* --------------------------------------------------------------------- */

void
sl_webcam_device_free (gpointer device)
{
  SlWebcamDevice *dev = device;

  if (!dev)
    return;
  g_free (dev->path);
  g_free (dev->label);
  g_free (dev);
}

void
sl_webcam_mode_free (gpointer mode)
{
  g_free (mode);
}

GPtrArray *
sl_webcam_list_devices (void)
{
  GPtrArray *result = g_ptr_array_new_with_free_func (sl_webcam_device_free);
  GstDeviceMonitor *monitor;
  GList *devices;
  g_autoptr (GError) error = NULL;

  if (!sl_gst_init (&error)) {
    g_warning ("%s", error ? error->message : "GStreamer init gagal");
    return result;
  }

  monitor = gst_device_monitor_new ();
  if (!monitor)
    return result;

  if (!gst_device_monitor_add_filter (monitor, "Video/Source", NULL) ||
      !gst_device_monitor_start (monitor)) {
    gst_object_unref (monitor);
    return result;
  }

  devices = gst_device_monitor_get_devices (monitor);
  for (GList *l = devices; l; l = l->next) {
    GstDevice *device = l->data;
    GstStructure *props = gst_device_get_properties (device);
    const char *path = props ? gst_structure_get_string (props, "object.path") : NULL;
    char *name = gst_device_get_display_name (device);

    if (path && g_str_has_prefix (path, "v4l2:")) {
      SlWebcamDevice *info = g_new0 (SlWebcamDevice, 1);
      info->path = g_strdup (path + strlen ("v4l2:"));
      info->label = name ? g_strdup (name) : g_path_get_basename (info->path);
      g_ptr_array_add (result, info);
    }

    g_free (name);
    if (props)
      gst_structure_free (props);
    gst_object_unref (device);
  }
  g_list_free (devices);

  gst_device_monitor_stop (monitor);
  gst_object_unref (monitor);

  return result;
}

static int
cmp_mode (gconstpointer a, gconstpointer b)
{
  const SlWebcamMode *ma = *(SlWebcamMode * const *) a;
  const SlWebcamMode *mb = *(SlWebcamMode * const *) b;
  gint64 pa = (gint64) ma->width * ma->height;
  gint64 pb = (gint64) mb->width * mb->height;

  if (pa != pb)
    return pa > pb ? -1 : 1;
  if (ma->fps != mb->fps)
    return ma->fps > mb->fps ? -1 : 1;
  if (ma->mjpeg != mb->mjpeg)
    return ma->mjpeg ? -1 : 1;
  return 0;
}

static double
fraction_value (const GValue *value, double fallback)
{
  if (GST_VALUE_HOLDS_FRACTION (value)) {
    gint num = gst_value_get_fraction_numerator (value);
    gint den = gst_value_get_fraction_denominator (value);
    if (den > 0)
      return (double) num / (double) den;
  } else if (G_VALUE_HOLDS_DOUBLE (value)) {
    return g_value_get_double (value);
  } else if (G_VALUE_HOLDS_INT (value)) {
    return (double) g_value_get_int (value);
  }
  return fallback;
}

GPtrArray *
sl_webcam_list_modes (const char *path)
{
  GPtrArray *modes = g_ptr_array_new_with_free_func (sl_webcam_mode_free);
  GstDeviceMonitor *monitor;
  GList *devices;
  g_autoptr (GError) error = NULL;
  g_autofree char *want = NULL;

  if (!path || !*path)
    return modes;
  if (!sl_gst_init (&error))
    return modes;

  want = g_strdup_printf ("v4l2:%s", path);
  monitor = gst_device_monitor_new ();
  if (!monitor)
    return modes;

  if (!gst_device_monitor_add_filter (monitor, "Video/Source", NULL) ||
      !gst_device_monitor_start (monitor)) {
    gst_object_unref (monitor);
    return modes;
  }

  devices = gst_device_monitor_get_devices (monitor);
  for (GList *l = devices; l; l = l->next) {
    GstDevice *device = l->data;
    GstStructure *props = gst_device_get_properties (device);
    const char *dev_path = props ? gst_structure_get_string (props, "object.path") : NULL;

    if (dev_path && strcmp (dev_path, want) == 0) {
      GstCaps *caps = gst_device_get_caps (device);

      if (caps) {
        guint n = gst_caps_get_size (caps);

        for (guint i = 0; i < n; i++) {
          const GstStructure *st = gst_caps_get_structure (caps, i);
          const char *name = gst_structure_get_name (st);
          gboolean is_mjpeg = g_str_equal (name, "image/jpeg");
          const GValue *wv, *hv, *fv;
          int w, h;
          double fps;
          gboolean dup = FALSE;

          if (!is_mjpeg && !g_str_equal (name, "video/x-raw"))
            continue;

          wv = gst_structure_get_value (st, "width");
          hv = gst_structure_get_value (st, "height");
          if (!wv || !hv || !G_VALUE_HOLDS_INT (wv) || !G_VALUE_HOLDS_INT (hv))
            continue;
          w = g_value_get_int (wv);
          h = g_value_get_int (hv);
          if (w <= 0 || h <= 0)
            continue;

          fv = gst_structure_get_value (st, "framerate");
          fps = fv ? fraction_value (fv, 30.0) : 30.0;
          if (fps <= 0.0 || fps > 240.0)
            fps = 30.0;

          for (guint k = 0; k < modes->len; k++) {
            SlWebcamMode *m = g_ptr_array_index (modes, k);
            if (m->width == w && m->height == h && m->mjpeg == is_mjpeg &&
                (int) (m->fps + 0.5) == (int) (fps + 0.5)) {
              dup = TRUE;
              break;
            }
          }
          if (dup)
            continue;

          SlWebcamMode *mode = g_new0 (SlWebcamMode, 1);
          mode->width = w;
          mode->height = h;
          mode->fps = fps;
          mode->mjpeg = is_mjpeg;
          g_ptr_array_add (modes, mode);
        }
        gst_caps_unref (caps);
      }
      if (props)
        gst_structure_free (props);
      gst_object_unref (device);
      break;
    }

    if (props)
      gst_structure_free (props);
    gst_object_unref (device);
  }
  g_list_free (devices);

  gst_device_monitor_stop (monitor);
  gst_object_unref (monitor);

  g_ptr_array_sort (modes, cmp_mode);
  return modes;
}

/* --------------------------------------------------------------------- */
/* X11 windows                                                           */
/* --------------------------------------------------------------------- */

void
sl_window_info_free (gpointer info)
{
  SlWindowInfo *win = info;

  if (!win)
    return;
  g_free (win->title);
  g_free (win);
}

#ifdef HAVE_X11
static gboolean
get_window_title (Display *dpy, Window window, char **title)
{
  Atom net_name = XInternAtom (dpy, "_NET_WM_NAME", False);
  Atom utf8 = XInternAtom (dpy, "UTF8_STRING", False);
  Atom actual_type = None;
  int actual_format = 0;
  unsigned long nitems = 0, bytes_after = 0;
  unsigned char *data = NULL;

  *title = NULL;
  if (XGetWindowProperty (dpy, window, net_name, 0, 1024, False, utf8, &actual_type,
                          &actual_format, &nitems, &bytes_after, &data) == Success &&
      data && nitems > 0) {
    *title = g_strndup ((const char *) data, nitems);
    XFree (data);
    if (*title && **title)
      return TRUE;
    g_clear_pointer (title, g_free);
  }

  {
    char *legacy = NULL;
    if (XFetchName (dpy, window, &legacy) && legacy) {
      *title = g_strdup (legacy);
      XFree (legacy);
      return *title && **title;
    }
  }
  return FALSE;
}

static gboolean
window_is_interesting (Display *dpy, Window window)
{
  XWindowAttributes attrs;
  Atom skip_taskbar = XInternAtom (dpy, "_NET_WM_STATE_SKIP_TASKBAR", False);
  Atom skip_pager = XInternAtom (dpy, "_NET_WM_STATE_SKIP_PAGER", False);
  Atom state = XInternAtom (dpy, "_NET_WM_STATE", False);
  Atom actual_type = None;
  int actual_format = 0;
  unsigned long nitems = 0, bytes_after = 0;
  unsigned char *data = NULL;
  gboolean skip = FALSE;

  if (!XGetWindowAttributes (dpy, window, &attrs))
    return FALSE;
  if (attrs.map_state != IsViewable || attrs.width < 32 || attrs.height < 32)
    return FALSE;

  if (XGetWindowProperty (dpy, window, state, 0, 32, False, XA_ATOM, &actual_type,
                          &actual_format, &nitems, &bytes_after, &data) == Success && data) {
    Atom *atoms = (Atom *) data;
    for (unsigned long i = 0; i < nitems; i++) {
      if (atoms[i] == skip_taskbar || atoms[i] == skip_pager) {
        skip = TRUE;
        break;
      }
    }
    XFree (data);
  }

  return !skip;
}

static void
collect_windows (Display *dpy, Window parent, GPtrArray *out, int depth)
{
  Window root_return, parent_return;
  Window *children = NULL;
  unsigned int nchildren = 0;

  if (depth > 8)
    return;
  if (!XQueryTree (dpy, parent, &root_return, &parent_return, &children, &nchildren))
    return;

  for (unsigned int i = 0; i < nchildren; i++) {
    Window win = children[i];
    char *title = NULL;

    if (window_is_interesting (dpy, win) && get_window_title (dpy, win, &title)) {
      XWindowAttributes attrs;
      if (XGetWindowAttributes (dpy, win, &attrs)) {
        SlWindowInfo *info = g_new0 (SlWindowInfo, 1);
        info->xid = (unsigned long) win;
        info->title = title;
        info->width = attrs.width;
        info->height = attrs.height;
        g_ptr_array_add (out, info);
        title = NULL;
      }
      g_free (title);
    }
    collect_windows (dpy, win, out, depth + 1);
  }

  if (children)
    XFree (children);
}
#endif

GPtrArray *
sl_x11_list_windows (void)
{
  GPtrArray *out = g_ptr_array_new_with_free_func (sl_window_info_free);
#ifdef HAVE_X11
  Display *dpy = XOpenDisplay (NULL);

  if (!dpy)
    return out;

  collect_windows (dpy, DefaultRootWindow (dpy), out, 0);
  XCloseDisplay (dpy);
#endif
  return out;
}

gboolean
sl_session_is_wayland (void)
{
  const char *session = g_getenv ("XDG_SESSION_TYPE");

  if (g_getenv ("WAYLAND_DISPLAY") && (!session || strcmp (session, "wayland") == 0))
    return TRUE;
  if (session && g_ascii_strcasecmp (session, "wayland") == 0)
    return TRUE;
  return FALSE;
}

/* --------------------------------------------------------------------- */
/* XDG Desktop Portal ScreenCast over GDBus                              */
/* --------------------------------------------------------------------- */

typedef enum {
  PORTAL_STEP_CREATE = 0,
  PORTAL_STEP_SELECT,
  PORTAL_STEP_START,
  PORTAL_STEP_OPEN,
} PortalStep;

struct _SlPortal {
  GDBusConnection *bus;
  GDBusProxy *proxy;
  GCancellable *cancellable;
  char *sender_token;
  guint token_counter;

  char *session_handle;
  char *request_path;
  gulong signal_id;
  guint64 req_seq;
  gboolean reply_received;
  PortalStep step;

  SlSourceType type;
  guint32 node_id;
  guint64 serial;
  char *parent_window;
  SlPortalReadyFunc callback;
  gpointer user_data;
  gboolean finished;
};

typedef struct {
  SlPortal *portal;
  guint64 req_seq;
} PortalCall;

static void portal_step_select_sources (SlPortal *portal);
static void portal_step_start (SlPortal *portal);
static void portal_step_open_remote (SlPortal *portal);

static void
portal_finish_error (SlPortal *portal, GError *error)
{
  SlPortalReadyFunc cb;
  gpointer user_data;

  if (portal->finished)
    return;
  portal->finished = TRUE;
  cb = portal->callback;
  user_data = portal->user_data;
  portal->callback = NULL;
  portal->user_data = NULL;

  if (cb)
    cb (portal, -1, 0, error, user_data);
}

static char *
portal_make_token (SlPortal *portal)
{
  return g_strdup_printf ("sl%u_%d", portal->token_counter++,
                          (int) (g_get_monotonic_time () % 100000));
}

static GVariant *
dict_add (GVariant *dict, const char *key, GVariant *value)
{
  GVariantBuilder builder;

  g_variant_builder_init (&builder, G_VARIANT_TYPE ("a{sv}"));
  if (dict) {
    GVariantIter iter;
    GVariant *item;

    g_variant_iter_init (&iter, dict);
    while ((item = g_variant_iter_next_value (&iter))) {
      g_variant_builder_add_value (&builder, item);
      g_variant_unref (item);
    }
    g_variant_unref (dict);
  }
  g_variant_builder_add (&builder, "{sv}", key, value);
  return g_variant_builder_end (&builder);
}

static void
portal_unsubscribe (SlPortal *portal)
{
  portal->req_seq++;
  if (portal->signal_id && portal->bus) {
    g_dbus_connection_signal_unsubscribe (portal->bus, portal->signal_id);
    portal->signal_id = 0;
  }
  g_clear_pointer (&portal->request_path, g_free);
}

static void
portal_on_response (GDBusConnection *connection, const char *sender, const char *object_path,
                    const char *interface, const char *signal, GVariant *params,
                    gpointer user_data)
{
  SlPortal *portal = user_data;
  guint result = 0;
  GVariant *results = NULL;
  g_autoptr (GError) error = NULL;

  (void) connection;
  (void) sender;
  (void) object_path;
  (void) interface;
  (void) signal;

  if (portal->finished)
    return;

  g_variant_get (params, "(u@a{sv})", &result, &results);

  if (result != 0) {
    if (result == 1)
      error = g_error_new (G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                           "Izin screen capture ditolak");
    else if (result == 2)
      error = g_error_new (G_IO_ERROR, G_IO_ERROR_CANCELLED,
                           "Permintaan screen capture dibatalkan");
    else
      error = g_error_new (G_IO_ERROR, G_IO_ERROR_FAILED,
                           "Permintaan capture gagal (kode %u)", result);
    g_variant_unref (results);
    portal_unsubscribe (portal);
    portal_finish_error (portal, error);
    return;
  }

  portal_unsubscribe (portal);

  switch (portal->step) {
  case PORTAL_STEP_CREATE: {
    GVariant *session_handle = g_variant_lookup_value (results, "session_handle", NULL);
    gboolean handle_ok = session_handle &&
                         (g_variant_is_of_type (session_handle, G_VARIANT_TYPE_STRING) ||
                          g_variant_is_of_type (session_handle, G_VARIANT_TYPE_OBJECT_PATH));

    if (!handle_ok) {
      error = g_error_new (G_IO_ERROR, G_IO_ERROR_FAILED,
                           "Portal tidak mengembalikan sesi capture");
      if (session_handle)
        g_variant_unref (session_handle);
      g_variant_unref (results);
      portal_finish_error (portal, error);
      return;
    }
    g_free (portal->session_handle);
    portal->session_handle = g_variant_dup_string (session_handle, NULL);
    g_variant_unref (session_handle);
    g_variant_unref (results);
    portal_step_select_sources (portal);
    return;
  }
  case PORTAL_STEP_SELECT:
    g_variant_unref (results);
    portal_step_start (portal);
    return;
  case PORTAL_STEP_START: {
    GVariant *streams = g_variant_lookup_value (results, "streams", NULL);
    guint32 node_id = 0;
    guint64 serial = 0;
    gboolean have = FALSE;

    if (streams && g_variant_is_of_type (streams, G_VARIANT_TYPE ("a(ua{sv})"))) {
      GVariantIter iter;
      GVariant *item;

      g_variant_iter_init (&iter, streams);
      while ((item = g_variant_iter_next_value (&iter))) {
        if (g_variant_is_of_type (item, G_VARIANT_TYPE ("(ua{sv})"))) {
          GVariant *props = NULL;
          GVariant *serial_var = NULL;
          g_variant_get (item, "(u@a{sv})", &node_id, &props);
          if (props) {
            serial_var = g_variant_lookup_value (props, "pipewire-serial", NULL);
            if (serial_var) {
              if (g_variant_is_of_type (serial_var, G_VARIANT_TYPE_UINT64))
                serial = g_variant_get_uint64 (serial_var);
              else if (g_variant_is_of_type (serial_var, G_VARIANT_TYPE_UINT32))
                serial = g_variant_get_uint32 (serial_var);
              g_variant_unref (serial_var);
            }
            g_variant_unref (props);
          }
          have = TRUE;
        }
        g_variant_unref (item);
        if (have)
          break;
      }
    }
    if (streams)
      g_variant_unref (streams);
    g_variant_unref (results);

    if (!have || (node_id == 0 && serial == 0)) {
      error = g_error_new (G_IO_ERROR, G_IO_ERROR_FAILED,
                           "Portal tidak mengembalikan stream capture");
      portal_finish_error (portal, error);
      return;
    }

    portal->node_id = node_id;
    portal->serial = serial;
    portal_step_open_remote (portal);
    return;
  }
  case PORTAL_STEP_OPEN:
    g_variant_unref (results);
    return;
  }
}

static void
portal_on_method_reply (GObject *source, GAsyncResult *res, gpointer user_data)
{
  PortalCall *call = user_data;
  SlPortal *portal = call->portal;
  guint64 seq = call->req_seq;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_proxy_call_finish (G_DBUS_PROXY (source), res, &error);
  const char *handle = NULL;

  g_free (call);

  if (!reply && g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;

  if (portal->finished || seq != portal->req_seq)
    return;

  if (!reply) {
    portal_finish_error (portal, error);
    return;
  }

  g_variant_get (reply, "(&o)", &handle);
  portal->reply_received = TRUE;

  /* Some portal backends ignore handle_token and pick their own request
   * path; subscribe to that path when it differs from the predicted one. */
  if (handle && portal->signal_id && portal->request_path &&
      strcmp (handle, portal->request_path) != 0) {
    g_autofree char *owner = g_dbus_proxy_get_name_owner (portal->proxy);

    g_dbus_connection_signal_unsubscribe (portal->bus, portal->signal_id);
    g_free (portal->request_path);
    portal->request_path = g_strdup (handle);
    portal->signal_id = g_dbus_connection_signal_subscribe (
        portal->bus, owner ? owner : "org.freedesktop.portal.Desktop",
        "org.freedesktop.portal.Request", "Response", portal->request_path, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, portal_on_response, portal, NULL);
  }
}

static void
portal_issue_request (SlPortal *portal, PortalStep step, const char *method,
                      const char *handle_token, GVariant *params)
{
  g_autofree char *path = g_strdup_printf (
      "/org/freedesktop/portal/desktop/request/%s/%s", portal->sender_token, handle_token);
  g_autofree char *owner = g_dbus_proxy_get_name_owner (portal->proxy);
  PortalCall *call;

  portal_unsubscribe (portal);
  portal->req_seq++;
  portal->step = step;
  portal->reply_received = FALSE;
  portal->request_path = g_strdup (path);
  portal->signal_id = g_dbus_connection_signal_subscribe (
      portal->bus, owner ? owner : "org.freedesktop.portal.Desktop",
      "org.freedesktop.portal.Request", "Response", path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
      portal_on_response, portal, NULL);

  call = g_new0 (PortalCall, 1);
  call->portal = portal;
  call->req_seq = portal->req_seq;
  g_dbus_proxy_call (portal->proxy, method, params, G_DBUS_CALL_FLAGS_NONE, -1,
                     portal->cancellable, portal_on_method_reply, call);
}

static void
portal_step_create_session (SlPortal *portal)
{
  g_autofree char *handle_token = portal_make_token (portal);
  g_autofree char *session_token = portal_make_token (portal);
  GVariant *options = g_variant_new_array (G_VARIANT_TYPE ("{sv}"), NULL, 0);

  options = dict_add (options, "handle_token", g_variant_new_string (handle_token));
  options = dict_add (options, "session_handle_token", g_variant_new_string (session_token));
  portal_issue_request (portal, PORTAL_STEP_CREATE, "CreateSession", handle_token,
                        g_variant_new ("(@a{sv})", options));
}

static void
portal_step_select_sources (SlPortal *portal)
{
  g_autofree char *handle_token = portal_make_token (portal);
  GVariant *options = g_variant_new_array (G_VARIANT_TYPE ("{sv}"), NULL, 0);
  guint32 types = 3;

  if (portal->type == SL_SOURCE_SCREEN)
    types = 1; /* MONITOR */
  else if (portal->type == SL_SOURCE_WINDOW)
    types = 2; /* WINDOW */

  options = dict_add (options, "handle_token", g_variant_new_string (handle_token));
  options = dict_add (options, "types", g_variant_new_uint32 (types));
  options = dict_add (options, "multiple", g_variant_new_boolean (FALSE));
  options = dict_add (options, "cursor_mode", g_variant_new_uint32 (2)); /* embedded */
  options = dict_add (options, "persist_mode", g_variant_new_uint32 (0));

  portal_issue_request (portal, PORTAL_STEP_SELECT, "SelectSources", handle_token,
                        g_variant_new ("(o@a{sv})", portal->session_handle, options));
}

static void
portal_step_start (SlPortal *portal)
{
  g_autofree char *handle_token = portal_make_token (portal);
  GVariant *options = g_variant_new_array (G_VARIANT_TYPE ("{sv}"), NULL, 0);
  const char *parent = portal->parent_window ? portal->parent_window : "";

  options = dict_add (options, "handle_token", g_variant_new_string (handle_token));
  portal_issue_request (portal, PORTAL_STEP_START, "Start", handle_token,
                        g_variant_new ("(os@a{sv})", portal->session_handle, parent,
                                       options));
}

static void
portal_step_open_remote (SlPortal *portal)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GUnixFDList) fd_list = NULL;
  g_autoptr (GVariant) reply = NULL;
  GVariant *options;
  guint32 node_id = portal->node_id;
  int fd = -1;
  SlPortalReadyFunc cb;
  gpointer user_data;

  options = g_variant_new_array (G_VARIANT_TYPE ("{sv}"), NULL, 0);
  reply = g_dbus_connection_call_with_unix_fd_list_sync (
      portal->bus, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
      "org.freedesktop.portal.ScreenCast", "OpenPipeWireRemote",
      g_variant_new ("(o@a{sv})", portal->session_handle, options),
      G_VARIANT_TYPE ("(h)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, &fd_list,
      portal->cancellable, &error);

  if (!reply) {
    if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      portal_finish_error (portal, error);
    return;
  }

  if (fd_list) {
    gint32 index = -1;
    g_variant_get (reply, "(h)", &index);
    fd = g_unix_fd_list_get (fd_list, index, &error);
  } else {
    g_set_error (&error, G_IO_ERROR, G_IO_ERROR_FAILED,
                 "Portal tidak memberikan file descriptor PipeWire");
  }

  if (fd < 0) {
    if (error) {
      portal_finish_error (portal, error);
    } else {
      g_autoptr (GError) e = g_error_new (G_IO_ERROR, G_IO_ERROR_FAILED,
                                          "Gagal membuka PipeWire remote portal");
      portal_finish_error (portal, e);
    }
    return;
  }

  if (portal->finished) {
    close (fd);
    return;
  }
  portal->finished = TRUE;
  cb = portal->callback;
  user_data = portal->user_data;
  portal->callback = NULL;
  portal->user_data = NULL;
  if (cb)
    cb (portal, fd, node_id, NULL, user_data);
  else
    close (fd);
}

SlPortal *
sl_portal_new (GDBusConnection *bus)
{
  SlPortal *portal;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) version_prop = NULL;

  if (!bus)
    return NULL;

  portal = g_new0 (SlPortal, 1);
  portal->bus = g_object_ref (bus);

  {
    const char *unique = g_dbus_connection_get_unique_name (bus);
    GString *tok = g_string_new (unique ? unique + 1 : "anon");

    for (char *p = tok->str; *p; p++) {
      if (*p == '.' || *p == ':')
        *p = '_';
    }
    portal->sender_token = g_string_free (tok, FALSE);
  }

  portal->proxy = g_dbus_proxy_new_sync (
      bus, G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START, NULL,
      "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
      "org.freedesktop.portal.ScreenCast", NULL, &error);
  if (!portal->proxy) {
    g_warning ("Portal ScreenCast tidak tersedia: %s", error ? error->message : "?");
    sl_portal_free (portal);
    return NULL;
  }

  version_prop = g_dbus_proxy_get_cached_property (portal->proxy, "version");
  if (version_prop) {
    guint32 version = g_variant_get_uint32 (version_prop);
    if (version < 3) {
      g_warning ("Portal ScreenCast versi %u terlalu lama", version);
      sl_portal_free (portal);
      return NULL;
    }
  }

  portal->cancellable = g_cancellable_new ();
  return portal;
}

static void
portal_close_session (SlPortal *portal)
{
  if (portal && portal->session_handle && portal->bus) {
    g_dbus_connection_call (portal->bus, "org.freedesktop.portal.Desktop",
                            portal->session_handle, "org.freedesktop.portal.Session", "Close",
                            NULL, NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
  }
  if (portal) {
    g_clear_pointer (&portal->session_handle, g_free);
    portal->node_id = 0;
    portal->serial = 0;
  }
}

void
sl_portal_start (SlPortal *portal, SlSourceType type, const char *parent_window,
                 SlPortalReadyFunc callback, gpointer user_data)
{
  if (!portal || !callback) {
    if (callback) {
      g_autoptr (GError) err = g_error_new (G_IO_ERROR, G_IO_ERROR_FAILED,
                                            "Portal tidak tersedia");
      callback (portal, -1, 0, err, user_data);
    }
    return;
  }

  if (portal->cancellable)
    g_cancellable_reset (portal->cancellable);
  portal_close_session (portal);
  portal->finished = FALSE;
  portal->node_id = 0;
  portal->serial = 0;
  portal->type = type;
  portal->callback = callback;
  portal->user_data = user_data;
  g_free (portal->parent_window);
  portal->parent_window = g_strdup (parent_window ? parent_window : "");
  portal_step_create_session (portal);
}

void
sl_portal_reopen_remote (SlPortal *portal, SlPortalReadyFunc callback, gpointer user_data)
{
  if (!portal || !portal->session_handle || (portal->node_id == 0 && portal->serial == 0)) {
    if (callback) {
      g_autoptr (GError) err = g_error_new (G_IO_ERROR, G_IO_ERROR_FAILED,
                                            "Sesi screen capture belum tersedia");
      callback (portal, -1, 0, err, user_data);
    }
    return;
  }
  if (portal->cancellable)
    g_cancellable_reset (portal->cancellable);
  portal->finished = FALSE;
  portal->callback = callback;
  portal->user_data = user_data;
  portal_step_open_remote (portal);
}

gboolean
sl_portal_has_session (SlPortal *portal)
{
  return portal && portal->session_handle && (portal->node_id != 0 || portal->serial != 0);
}

guint32
sl_portal_get_node (SlPortal *portal)
{
  return portal ? portal->node_id : 0;
}

guint64
sl_portal_get_serial (SlPortal *portal)
{
  return portal ? portal->serial : 0;
}

void
sl_portal_cancel (SlPortal *portal)
{
  if (!portal)
    return;
  if (portal->cancellable)
    g_cancellable_cancel (portal->cancellable);
  portal_unsubscribe (portal);
  portal->finished = TRUE;
  portal->callback = NULL;
  portal->user_data = NULL;
}

void
sl_portal_free (SlPortal *portal)
{
  if (!portal)
    return;
  portal_unsubscribe (portal);
  if (portal->cancellable)
    g_cancellable_cancel (portal->cancellable);
  portal_close_session (portal);
  g_clear_object (&portal->cancellable);
  g_clear_object (&portal->proxy);
  g_clear_object (&portal->bus);
  g_free (portal->sender_token);
  g_free (portal->session_handle);
  g_free (portal->parent_window);
  g_free (portal);
}
