#include "window.h"
#include "audio.h"
#include "preview.h"

#include <string.h>
#include <unistd.h>

#ifdef GDK_WINDOWING_WAYLAND
#include <gdk/wayland/gdkwayland.h>
#endif

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static GtkWidget *
label_new (const char *text, const char *css_class)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_xalign (GTK_LABEL (label), 0.0f);
  if (css_class)
    gtk_widget_add_css_class (label, css_class);
  return label;
}

static GtkWidget *
hint_label_new (const char *text)
{
  GtkWidget *label = label_new (text, "sl-hint");

  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  return label;
}

/* Vertical field: label above the control, with space below. */
static GtkWidget *
field_new (const char *title, GtkWidget *control)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  GtkWidget *label = label_new (title, "sl-field-label");

  gtk_box_append (GTK_BOX (box), label);
  gtk_box_append (GTK_BOX (box), control);
  gtk_widget_set_margin_bottom (box, 16);
  return box;
}

static void
set_css_class (GtkWidget *widget, const char *name, gboolean enabled)
{
  if (!widget)
    return;
  if (enabled)
    gtk_widget_add_css_class (widget, name);
  else
    gtk_widget_remove_css_class (widget, name);
}

/* Horizontal slider with a right aligned value label. */
typedef struct {
  GtkWidget *box;
  GtkWidget *scale;
  GtkWidget *value;
} SliderRow;

static void
slider_changed (GtkRange *range, gpointer user_data)
{
  SliderRow *row_data = user_data;
  double v = gtk_range_get_value (range);
  g_autofree char *text = g_strdup_printf ("%d%%", (int) (v * 100.0 + 0.5));

  gtk_label_set_text (GTK_LABEL (row_data->value), text);
}

static SliderRow *
slider_row_new (const char *title, double value, double min, double max)
{
  SliderRow *s = g_new0 (SliderRow, 1);
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *label = label_new (title, "sl-field-label");

  s->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  s->scale = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, min, max, 0.05);
  gtk_scale_set_draw_value (GTK_SCALE (s->scale), FALSE);
  gtk_range_set_value (GTK_RANGE (s->scale), value);
  gtk_widget_set_hexpand (s->scale, TRUE);
  gtk_widget_set_size_request (s->scale, 120, -1);

  gtk_widget_set_hexpand (label, TRUE);
  s->value = label_new ("", "sl-value");
  gtk_label_set_xalign (GTK_LABEL (s->value), 1.0f);

  gtk_box_append (GTK_BOX (head), label);
  gtk_box_append (GTK_BOX (head), s->value);
  gtk_box_append (GTK_BOX (s->box), head);
  gtk_box_append (GTK_BOX (s->box), s->scale);

  g_signal_connect (s->scale, "value-changed", G_CALLBACK (slider_changed), s);
  slider_changed (GTK_RANGE (s->scale), s);
  gtk_widget_set_margin_bottom (s->box, 12);
  return s;
}

static void
combo_bind_label (GtkListItemFactory *factory, GtkListItem *item, gpointer user_data)
{
  GtkWidget *label = gtk_list_item_get_child (item);
  GtkStringObject *obj = gtk_list_item_get_item (item);

  (void) factory;
  (void) user_data;
  gtk_label_set_text (GTK_LABEL (label), gtk_string_object_get_string (obj));
}

static void
combo_setup_label (GtkListItemFactory *factory, GtkListItem *item, gpointer user_data)
{
  GtkWidget *label = gtk_label_new (NULL);

  (void) factory;
  gtk_label_set_xalign (GTK_LABEL (label), 0.0f);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  if (user_data)
    gtk_widget_set_hexpand (label, TRUE);
  gtk_list_item_set_child (item, label);
}

/* Long device names must not widen the side panel: the button label is
 * ellipsized, while the popover list keeps the full text. */
static void
combo_make_shrinkable (GtkWidget *combo)
{
  GtkListItemFactory *factory = gtk_signal_list_item_factory_new ();

  g_signal_connect (factory, "setup", G_CALLBACK (combo_setup_label), GINT_TO_POINTER (1));
  g_signal_connect (factory, "bind", G_CALLBACK (combo_bind_label), NULL);
  gtk_drop_down_set_factory (GTK_DROP_DOWN (combo), factory);
  g_object_unref (factory);
}

/* A drop down built from a NULL terminated list of labels. */
static GtkWidget *
combo_new (const char *const *labels)
{
  static const char *const empty[] = {NULL};
  GtkWidget *combo = gtk_drop_down_new_from_strings (labels ? labels : empty);

  gtk_widget_set_hexpand (combo, TRUE);
  combo_make_shrinkable (combo);
  return combo;
}

/* ------------------------------------------------------------------ */
/* Window state                                                        */
/* ------------------------------------------------------------------ */

typedef enum {
  PENDING_NONE = 0,
  PENDING_PREVIEW,
  PENDING_LIVE,
  PENDING_TEST,
  PENDING_PROMPT, /* explicit "Berikan izin capture" click */
} PendingAction;

struct _SlWindow {
  GtkApplication *app;
  GtkWindow *window;
  SlSystemInfo *sysinfo;
  SlConfig *config;
  SlEngine *engine;
  SlPreview *preview;
  SlPortal *portal;
  GDBusConnection *bus;
  char *portal_parent;

  /* lifecycle */
  gboolean closing;
  gboolean live_active;
  gboolean test_active;
  gboolean portal_pending;
  gboolean suppress_auto_preview;
  gboolean updating_ui;
  SlEngineMode requested_mode;
  PendingAction pending_action;

  guint tick_id;
  guint autosave_id;
  guint preview_idle_id;
  guint test_timer_id;
  guint test_remaining;
  char *test_path;

  /* layout */
  GtkWidget *root;
  GtkWidget *body;
  GtkWidget *main_col;
  GtkWidget *side_panel;
  GtkWidget *stage;
  GtkWidget *stage_overlay;
  GtkWidget *stats_grid;
  gboolean compact;
  gboolean layout_applied;

  /* header */
  GtkWidget *header_dot;
  GtkWidget *status_label;
  GtkWidget *start_button;
  GtkWidget *stop_button;
  GtkWidget *test_button;

  /* messages */
  GtkWidget *error_label;
  GtkWidget *notice_label;

  /* preview */
  GtkWidget *preview_placeholder;

  /* connection */
  GtkWidget *server_entry;
  GtkWidget *streamkey_entry;
  GtkWidget *streamkey_masked;
  GtkWidget *title_entry;

  /* video */
  GtkWidget *resolution_combo;
  GtkWidget *fps_combo;
  GtkWidget *bitrate_scale;
  GtkWidget *bitrate_value;
  GtkWidget *bitrate_recommendation;
  GtkWidget *encoder_combo;
  GtkWidget *encoder_note;
  GtkWidget *fit_crop_check;

  /* source */
  GtkWidget *source_combo;
  GtkWidget *source_stack;
  GtkWidget *portal_box;
  GtkWidget *portal_button;
  GtkWidget *portal_info;
  GtkWidget *screen_hint;
  GtkWidget *window_hint;
  GtkWidget *x11_box;
  GtkWidget *webcam_device_combo;
  GtkWidget *webcam_mode_combo;
  GtkWidget *refresh_webcam_button;
  GtkWidget *x11_window_combo;
  GtkWidget *refresh_window_button;

  /* audio */
  GtkWidget *mic_combo;
  GtkWidget *mic_slider_box;
  GtkWidget *mic_mute_check;
  GtkWidget *desktop_combo;
  GtkWidget *desktop_slider_box;
  GtkWidget *desktop_mute_check;
  GtkWidget *mic_meter;
  GtkWidget *desktop_meter;
  GtkWidget *master_meter;
  SliderRow *mic_slider;
  SliderRow *desktop_slider;

  /* stats */
  GtkWidget *stat_fps;
  GtkWidget *stat_bitrate;
  GtkWidget *stat_dropped;
  GtkWidget *stat_cpu;
  GtkWidget *stat_memory;
  GtkWidget *stat_encoder;
  GtkWidget *stat_audio;
  GtkWidget *stat_duration;

  /* data */
  GPtrArray *webcams;
  GPtrArray *webcam_modes;
  GPtrArray *desktop_devices;
  GPtrArray *mics;
  GPtrArray *windows;
  gchar **source_ids;
  gint *resolution_widths;
  gint *resolution_heights;
  guint n_resolutions;
  gchar **fps_ids;
  gchar **encoder_ids;
  guint encoder_count;
};

static void update_controls (SlWindow *self);
static void apply_config_to_widgets (SlWindow *self);
static void collect_config_from_widgets (SlWindow *self);
static void schedule_autosave (SlWindow *self);
static void maybe_start_preview (SlWindow *self);
static void schedule_preview_restart (SlWindow *self);
static void restart_preview (SlWindow *self);
static gboolean start_pipeline_mode (SlWindow *self, SlEngineMode mode, int portal_fd,
                                     guint32 portal_node, guint64 portal_serial);
static void continue_start (SlWindow *self, SlEngineMode mode);
static void update_source_ui (SlWindow *self);
static void update_masked_key (SlWindow *self);
static void window_teardown_ui (SlWindow *self);
static void apply_responsive_layout (SlWindow *self, int width);

/* ------------------------------------------------------------------ */
/* Status helpers                                                      */
/* ------------------------------------------------------------------ */

static void
show_error (SlWindow *self, const char *message)
{
  if (!message || !*message) {
    gtk_label_set_text (GTK_LABEL (self->error_label), "");
    gtk_widget_set_visible (self->error_label, FALSE);
    return;
  }
  gtk_label_set_text (GTK_LABEL (self->error_label), message);
  gtk_widget_set_visible (self->error_label, TRUE);
}

static void
show_notice (SlWindow *self, const char *message)
{
  if (!message || !*message) {
    gtk_label_set_text (GTK_LABEL (self->notice_label), "");
    gtk_widget_set_visible (self->notice_label, FALSE);
    return;
  }
  gtk_label_set_text (GTK_LABEL (self->notice_label), message);
  gtk_widget_set_visible (self->notice_label, TRUE);
}

typedef enum {
  TALLY_IDLE = 0,
  TALLY_BUSY,
  TALLY_PREVIEW,
  TALLY_LIVE,
  TALLY_ERROR,
} TallyKind;

static void
set_status (SlWindow *self, const char *text, TallyKind kind)
{
  static const char *classes[] = {"sl-dot-idle", "sl-dot-busy", "sl-dot-preview",
                                  "sl-dot-live", "sl-dot-error"};

  gtk_label_set_text (GTK_LABEL (self->status_label), text);
  for (gsize i = 0; i < G_N_ELEMENTS (classes); i++)
    set_css_class (self->header_dot, classes[i], (gsize) kind == i);
  set_css_class (self->status_label, "sl-status-live", kind == TALLY_LIVE);
  set_css_class (self->status_label, "sl-status-error", kind == TALLY_ERROR);
}

static gboolean
source_is_wayland_capture (SlWindow *self)
{
  return sl_session_is_wayland () &&
         (self->config->source == SL_SOURCE_SCREEN || self->config->source == SL_SOURCE_WINDOW);
}

static gboolean
portal_session_active (SlWindow *self)
{
  return self->portal && sl_portal_has_session (self->portal);
}

static gboolean
has_capture_source (SlWindow *self)
{
  SlSourceType src = self->config->source;

  if (src == SL_SOURCE_WEBCAM)
    return self->config->webcam_device && *self->config->webcam_device;
  if (src == SL_SOURCE_WINDOW) {
    if (portal_session_active (self))
      return TRUE;
    return !sl_session_is_wayland () && self->config->window_xid && *self->config->window_xid;
  }
  if (src == SL_SOURCE_SCREEN)
    return portal_session_active (self) || !sl_session_is_wayland ();
  return TRUE;
}

/* ------------------------------------------------------------------ */
/* Config <-> widgets                                                  */
/* ------------------------------------------------------------------ */

static void
update_masked_key (SlWindow *self)
{
  const char *key = gtk_editable_get_text (GTK_EDITABLE (self->streamkey_entry));
  g_autofree char *masked = sl_mask_secret (key);

  gtk_label_set_text (GTK_LABEL (self->streamkey_masked), masked);
}

static void
encoder_note_update (SlWindow *self)
{
  const SlEncoderInfo *enc = NULL;
  guint sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (self->encoder_combo));

  if (self->encoder_ids && sel < self->encoder_count && strcmp (self->encoder_ids[sel], "auto") != 0)
    enc = sl_system_info_encoder_by_id (self->sysinfo, self->encoder_ids[sel]);

  if (!enc) {
    gtk_label_set_text (GTK_LABEL (self->encoder_note),
                        "Otomatis memilih hardware encoder yang tersedia, lalu x264 bila perlu.");
    return;
  }
  if (strcmp (enc->element, "vah264lpenc") == 0) {
    gtk_label_set_text (GTK_LABEL (self->encoder_note),
                        "Encoder Low Power memakai media engine, paling hemat daya, "
                        "dengan pilihan bitrate terbatas.");
  } else if (enc->kind == SL_ENCODER_KIND_HW) {
    gtk_label_set_text (GTK_LABEL (self->encoder_note),
                        "Hardware encoding aktif. Beban CPU rendah dan hemat daya.");
  } else {
    gtk_label_set_text (GTK_LABEL (self->encoder_note),
                        "Software encoding memakai CPU. Pilih 720x1280 untuk hasil terbaik.");
  }
}

static int
resolution_selected (SlWindow *self, int *width, int *height)
{
  guint sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (self->resolution_combo));

  if (sel >= self->n_resolutions)
    sel = 0;
  if (width)
    *width = self->resolution_widths[sel];
  if (height)
    *height = self->resolution_heights[sel];
  return (int) sel;
}

static void
bitrate_update_recommendation (SlWindow *self)
{
  int w = 720, h = 1280, fps = 30;
  guint fps_sel;
  g_autofree char *text = NULL;
  int rec;

  resolution_selected (self, &w, &h);
  fps_sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (self->fps_combo));
  if (self->fps_ids && g_strv_length (self->fps_ids) > fps_sel)
    fps = atoi (self->fps_ids[fps_sel]);

  rec = sl_recommended_bitrate (w, h, fps);
  text = g_strdup_printf ("Rekomendasi %d kbps untuk %dx%d @ %d fps", rec, w, h, fps);
  gtk_label_set_text (GTK_LABEL (self->bitrate_recommendation), text);

  if (self->bitrate_scale) {
    double cur = gtk_range_get_value (GTK_RANGE (self->bitrate_scale));
    g_autofree char *v = g_strdup_printf ("%d kbps", (int) (cur + 0.5));

    gtk_label_set_text (GTK_LABEL (self->bitrate_value), v);
  }
}

static void
on_bitrate_changed (GtkRange *range, gpointer user_data)
{
  SlWindow *self = user_data;
  g_autofree char *v = g_strdup_printf ("%d kbps", (int) (gtk_range_get_value (range) + 0.5));

  gtk_label_set_text (GTK_LABEL (self->bitrate_value), v);
  if (!self->updating_ui)
    schedule_autosave (self);
}

static void
on_encoder_changed (GObject *obj, GParamSpec *pspec, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) obj;
  (void) pspec;
  if (self->updating_ui)
    return;
  encoder_note_update (self);
}

static void
on_streamkey_changed (GtkEditable *editable, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) editable;
  update_masked_key (self);
}

static void
on_generic_changed (GObject *obj, GParamSpec *pspec, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) obj;
  (void) pspec;
  if (self->updating_ui)
    return;
  schedule_autosave (self);
}

static void
on_resolution_changed (GObject *obj, GParamSpec *pspec, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) obj;
  (void) pspec;
  if (self->updating_ui)
    return;
  bitrate_update_recommendation (self);
  schedule_autosave (self);
  restart_preview (self);
}

static void
on_fps_changed (GObject *obj, GParamSpec *pspec, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) obj;
  (void) pspec;
  if (self->updating_ui)
    return;
  bitrate_update_recommendation (self);
  schedule_autosave (self);
  restart_preview (self);
}

static void
on_mic_toggled (GtkCheckButton *btn, gpointer user_data)
{
  SlWindow *self = user_data;
  gboolean mute = gtk_check_button_get_active (btn);

  if (self->updating_ui)
    return;
  self->config->mic_mute = mute;
  sl_engine_update_audio (self->engine, TRUE, self->config->mic_volume, mute);
  if (self->mic_slider_box)
    gtk_widget_set_sensitive (self->mic_slider_box, !mute);
  schedule_autosave (self);
}

static void
on_desktop_toggled (GtkCheckButton *btn, gpointer user_data)
{
  SlWindow *self = user_data;
  gboolean mute = gtk_check_button_get_active (btn);

  if (self->updating_ui)
    return;
  self->config->desktop_mute = mute;
  sl_engine_update_audio (self->engine, FALSE, self->config->desktop_volume, mute);
  if (self->desktop_slider_box)
    gtk_widget_set_sensitive (self->desktop_slider_box, !mute);
  schedule_autosave (self);
}

static void
on_mic_volume_changed (GtkRange *range, gpointer user_data)
{
  SlWindow *self = user_data;
  double v = gtk_range_get_value (range);

  if (self->updating_ui)
    return;
  self->config->mic_volume = v;
  sl_engine_update_audio (self->engine, TRUE, v, self->config->mic_mute);
  schedule_autosave (self);
}

static void
on_desktop_volume_changed (GtkRange *range, gpointer user_data)
{
  SlWindow *self = user_data;
  double v = gtk_range_get_value (range);

  if (self->updating_ui)
    return;
  self->config->desktop_volume = v;
  sl_engine_update_audio (self->engine, FALSE, v, self->config->desktop_mute);
  schedule_autosave (self);
}

static void
collect_config_from_widgets (SlWindow *self)
{
  guint sel;

  if (self->updating_ui)
    return;

  g_free (self->config->rtmp_url);
  self->config->rtmp_url = g_strdup (gtk_editable_get_text (GTK_EDITABLE (self->server_entry)));
  g_strstrip (self->config->rtmp_url);

  sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (self->source_combo));
  if (self->source_ids && sel < g_strv_length (self->source_ids))
    self->config->source = sl_source_type_from_name (self->source_ids[sel]);

  if (self->webcams && self->webcams->len > 0) {
    guint dev_sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (self->webcam_device_combo));

    if (dev_sel < self->webcams->len) {
      SlWebcamDevice *dev = g_ptr_array_index (self->webcams, dev_sel);

      g_free (self->config->webcam_device);
      self->config->webcam_device = g_strdup (dev->path);
    }
  }
  if (self->webcam_modes && self->webcam_modes->len > 0) {
    guint mode_sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (self->webcam_mode_combo));

    if (mode_sel < self->webcam_modes->len) {
      SlWebcamMode *m = g_ptr_array_index (self->webcam_modes, mode_sel);

      self->config->webcam_width = m->width;
      self->config->webcam_height = m->height;
      self->config->webcam_fps = (int) (m->fps + 0.5);
      self->config->webcam_mjpeg = m->mjpeg;
    }
  }
  if (self->windows && self->windows->len > 0) {
    guint win_sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (self->x11_window_combo));

    if (win_sel < self->windows->len) {
      SlWindowInfo *win = g_ptr_array_index (self->windows, win_sel);

      g_free (self->config->window_xid);
      self->config->window_xid = g_strdup_printf ("%lu", win->xid);
    }
  }
  if (self->mics && self->mics->len > 0) {
    guint mic_sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (self->mic_combo));

    if (mic_sel < self->mics->len) {
      SlAudioDevice *dev = g_ptr_array_index (self->mics, mic_sel);

      g_free (self->config->mic_device);
      self->config->mic_device = g_strdup (dev->name);
    }
  }
  if (self->desktop_devices && self->desktop_devices->len > 0) {
    guint desk_sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (self->desktop_combo));

    if (desk_sel < self->desktop_devices->len) {
      SlAudioDevice *dev = g_ptr_array_index (self->desktop_devices, desk_sel);

      g_free (self->config->desktop_device);
      self->config->desktop_device = g_strdup (dev->name);
    }
  }

  resolution_selected (self, &self->config->width, &self->config->height);
  sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (self->fps_combo));
  if (self->fps_ids && sel < g_strv_length (self->fps_ids))
    self->config->fps = atoi (self->fps_ids[sel]);

  self->config->bitrate_kbps = (int) (gtk_range_get_value (GTK_RANGE (self->bitrate_scale)) + 0.5);
  self->config->mic_volume = self->mic_slider
                                 ? gtk_range_get_value (GTK_RANGE (self->mic_slider->scale))
                                 : self->config->mic_volume;
  self->config->desktop_volume = self->desktop_slider
                                     ? gtk_range_get_value (GTK_RANGE (self->desktop_slider->scale))
                                     : self->config->desktop_volume;
  self->config->mic_mute = gtk_check_button_get_active (GTK_CHECK_BUTTON (self->mic_mute_check));
  self->config->desktop_mute =
      gtk_check_button_get_active (GTK_CHECK_BUTTON (self->desktop_mute_check));
  self->config->fit_crop = gtk_check_button_get_active (GTK_CHECK_BUTTON (self->fit_crop_check));
}

static void
apply_config_to_widgets (SlWindow *self)
{
  SlConfig *cfg = self->config;

  self->updating_ui = TRUE;

  gtk_editable_set_text (GTK_EDITABLE (self->server_entry), cfg->rtmp_url ? cfg->rtmp_url : "");
  gtk_editable_set_text (GTK_EDITABLE (self->title_entry), "");

  /* source */
  if (self->source_ids) {
    const char *want = sl_source_type_name (cfg->source);

    for (guint i = 0; self->source_ids[i]; i++) {
      if (strcmp (self->source_ids[i], want) == 0) {
        gtk_drop_down_set_selected (GTK_DROP_DOWN (self->source_combo), i);
        break;
      }
    }
  }
  /* webcam */
  if (self->webcams) {
    for (guint i = 0; i < self->webcams->len; i++) {
      SlWebcamDevice *dev = g_ptr_array_index (self->webcams, i);

      if (g_strcmp0 (dev->path, cfg->webcam_device) == 0) {
        gtk_drop_down_set_selected (GTK_DROP_DOWN (self->webcam_device_combo), i);
        break;
      }
    }
  }
  /* window */
  if (self->windows) {
    for (guint i = 0; i < self->windows->len; i++) {
      SlWindowInfo *win = g_ptr_array_index (self->windows, i);
      g_autofree char *w = g_strdup_printf ("%lu", win->xid);

      if (g_strcmp0 (w, cfg->window_xid) == 0) {
        gtk_drop_down_set_selected (GTK_DROP_DOWN (self->x11_window_combo), i);
        break;
      }
    }
  }
  /* resolution */
  for (guint i = 0; i < self->n_resolutions; i++) {
    if (self->resolution_widths[i] == cfg->width && self->resolution_heights[i] == cfg->height) {
      gtk_drop_down_set_selected (GTK_DROP_DOWN (self->resolution_combo), i);
      break;
    }
  }
  /* fps */
  if (self->fps_ids) {
    g_autofree char *want = g_strdup_printf ("%d", cfg->fps);

    for (guint i = 0; self->fps_ids[i]; i++) {
      if (strcmp (self->fps_ids[i], want) == 0) {
        gtk_drop_down_set_selected (GTK_DROP_DOWN (self->fps_combo), i);
        break;
      }
    }
  }
  gtk_range_set_value (GTK_RANGE (self->bitrate_scale), cfg->bitrate_kbps);
  gtk_drop_down_set_selected (GTK_DROP_DOWN (self->encoder_combo), 0);
  gtk_check_button_set_active (GTK_CHECK_BUTTON (self->fit_crop_check), cfg->fit_crop);

  gtk_check_button_set_active (GTK_CHECK_BUTTON (self->mic_mute_check), cfg->mic_mute);
  gtk_check_button_set_active (GTK_CHECK_BUTTON (self->desktop_mute_check), cfg->desktop_mute);
  if (self->mic_slider) {
    gtk_range_set_value (GTK_RANGE (self->mic_slider->scale), cfg->mic_volume);
    gtk_widget_set_sensitive (self->mic_slider_box, !cfg->mic_mute);
  }
  if (self->desktop_slider) {
    gtk_range_set_value (GTK_RANGE (self->desktop_slider->scale), cfg->desktop_volume);
    gtk_widget_set_sensitive (self->desktop_slider_box, !cfg->desktop_mute);
  }
  if (self->mics) {
    for (guint i = 0; i < self->mics->len; i++) {
      SlAudioDevice *dev = g_ptr_array_index (self->mics, i);

      if (g_strcmp0 (dev->name, cfg->mic_device) == 0) {
        gtk_drop_down_set_selected (GTK_DROP_DOWN (self->mic_combo), i);
        break;
      }
    }
  }
  if (self->desktop_devices) {
    for (guint i = 0; i < self->desktop_devices->len; i++) {
      SlAudioDevice *dev = g_ptr_array_index (self->desktop_devices, i);

      if (g_strcmp0 (dev->name, cfg->desktop_device) == 0) {
        gtk_drop_down_set_selected (GTK_DROP_DOWN (self->desktop_combo), i);
        break;
      }
    }
  }

  self->updating_ui = FALSE;
  update_masked_key (self);
  encoder_note_update (self);
  bitrate_update_recommendation (self);
  update_source_ui (self);
  update_controls (self);
}

/* ------------------------------------------------------------------ */
/* Autosave                                                            */
/* ------------------------------------------------------------------ */

static void
save_config_now (SlWindow *self)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *path = sl_config_default_path ();

  if (!sl_config_save (self->config, path, &error))
    g_warning ("Gagal menyimpan konfigurasi: %s", error ? error->message : "?");
}

static gboolean
autosave_idle (gpointer data)
{
  SlWindow *self = data;

  self->autosave_id = 0;
  save_config_now (self);
  return G_SOURCE_REMOVE;
}

static void
schedule_autosave (SlWindow *self)
{
  collect_config_from_widgets (self);
  if (self->autosave_id)
    g_source_remove (self->autosave_id);
  self->autosave_id = g_timeout_add_seconds (1, autosave_idle, self);
}

/* ------------------------------------------------------------------ */
/* Lists: webcam, windows, audio                                       */
/* ------------------------------------------------------------------ */

static void
refresh_webcam_modes (SlWindow *self, const char *path)
{
  GtkStringList *model;
  const char **labels;
  guint n;

  if (self->webcam_modes) {
    g_ptr_array_free (self->webcam_modes, TRUE);
    self->webcam_modes = NULL;
  }
  self->webcam_modes = sl_webcam_list_modes (path);
  n = self->webcam_modes ? self->webcam_modes->len : 0;

  labels = g_new0 (const char *, n + 1);
  for (guint i = 0; i < n; i++) {
    SlWebcamMode *m = g_ptr_array_index (self->webcam_modes, i);

    labels[i] = g_strdup_printf ("%dx%d @ %d fps%s", m->width, m->height, (int) (m->fps + 0.5),
                                 m->mjpeg ? " MJPEG" : "");
  }
  model = gtk_string_list_new (n ? labels : NULL);
  self->updating_ui = TRUE;
  gtk_drop_down_set_model (GTK_DROP_DOWN (self->webcam_mode_combo), G_LIST_MODEL (model));
  g_object_unref (model);
  for (guint i = 0; i < n; i++)
    g_free ((char *) labels[i]);
  g_free (labels);

  for (guint i = 0; i < n; i++) {
    SlWebcamMode *m = g_ptr_array_index (self->webcam_modes, i);

    if (m->width == self->config->webcam_width && m->height == self->config->webcam_height &&
        (int) (m->fps + 0.5) == self->config->webcam_fps &&
        m->mjpeg == self->config->webcam_mjpeg) {
      gtk_drop_down_set_selected (GTK_DROP_DOWN (self->webcam_mode_combo), i);
      break;
    }
  }
  self->updating_ui = FALSE;
}

static void
refresh_webcams (SlWindow *self)
{
  GtkStringList *model;
  const char **labels;
  guint n;
  guint selected = 0;

  if (self->webcams)
    g_ptr_array_free (self->webcams, TRUE);
  self->webcams = sl_webcam_list_devices ();
  n = self->webcams->len;

  labels = g_new0 (const char *, n + 1);
  for (guint i = 0; i < n; i++) {
    SlWebcamDevice *dev = g_ptr_array_index (self->webcams, i);

    labels[i] = dev->label ? dev->label : dev->path;
  }
  model = gtk_string_list_new (n ? labels : NULL);
  self->updating_ui = TRUE;
  gtk_drop_down_set_model (GTK_DROP_DOWN (self->webcam_device_combo), G_LIST_MODEL (model));
  g_object_unref (model);
  g_free (labels);

  if (n > 0) {
    for (guint i = 0; i < n; i++) {
      SlWebcamDevice *dev = g_ptr_array_index (self->webcams, i);

      if (g_strcmp0 (dev->path, self->config->webcam_device) == 0) {
        selected = i;
        break;
      }
    }
    gtk_drop_down_set_selected (GTK_DROP_DOWN (self->webcam_device_combo), selected);
    refresh_webcam_modes (self,
                          ((SlWebcamDevice *) g_ptr_array_index (self->webcams, selected))->path);
  } else {
    refresh_webcam_modes (self, NULL);
  }
  self->updating_ui = FALSE;
}

static void
on_webcam_device_changed (GObject *obj, GParamSpec *pspec, gpointer user_data)
{
  SlWindow *self = user_data;
  guint sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (obj));

  (void) pspec;
  if (self->updating_ui)
    return;
  if (self->webcams && sel < self->webcams->len) {
    SlWebcamDevice *dev = g_ptr_array_index (self->webcams, sel);

    refresh_webcam_modes (self, dev->path);
    collect_config_from_widgets (self);
    schedule_autosave (self);
    restart_preview (self);
  }
}

static void
on_webcam_mode_changed (GObject *obj, GParamSpec *pspec, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) obj;
  (void) pspec;
  if (self->updating_ui)
    return;
  collect_config_from_widgets (self);
  schedule_autosave (self);
  restart_preview (self);
}

static void
on_refresh_webcam_clicked (GtkButton *btn, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) btn;
  refresh_webcams (self);
  collect_config_from_widgets (self);
  schedule_autosave (self);
  restart_preview (self);
}

static void
refresh_windows (SlWindow *self)
{
  GtkStringList *model;
  const char **labels;
  guint n;

  if (self->windows)
    g_ptr_array_free (self->windows, TRUE);
  self->windows = sl_x11_list_windows ();
  n = self->windows->len;

  labels = g_new0 (const char *, n + 1);
  for (guint i = 0; i < n; i++) {
    SlWindowInfo *win = g_ptr_array_index (self->windows, i);

    labels[i] = win->title ? win->title : "(tanpa judul)";
  }
  model = gtk_string_list_new (n ? labels : NULL);
  self->updating_ui = TRUE;
  gtk_drop_down_set_model (GTK_DROP_DOWN (self->x11_window_combo), G_LIST_MODEL (model));
  g_object_unref (model);
  g_free (labels);

  for (guint i = 0; i < n; i++) {
    SlWindowInfo *win = g_ptr_array_index (self->windows, i);
    g_autofree char *xid = g_strdup_printf ("%lu", win->xid);

    if (g_strcmp0 (xid, self->config->window_xid) == 0) {
      gtk_drop_down_set_selected (GTK_DROP_DOWN (self->x11_window_combo), i);
      break;
    }
  }
  self->updating_ui = FALSE;
}

static void
on_refresh_window_clicked (GtkButton *btn, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) btn;
  refresh_windows (self);
  collect_config_from_widgets (self);
  schedule_autosave (self);
  restart_preview (self);
}

static void
on_window_combo_changed (GObject *obj, GParamSpec *pspec, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) obj;
  (void) pspec;
  if (self->updating_ui)
    return;
  collect_config_from_widgets (self);
  schedule_autosave (self);
  restart_preview (self);
}

static void
refresh_audio (SlWindow *self)
{
  GtkStringList *model;
  const char **labels;

  if (self->mics)
    g_ptr_array_free (self->mics, TRUE);
  if (self->desktop_devices)
    g_ptr_array_free (self->desktop_devices, TRUE);
  self->mics = sl_audio_list_mics ();
  self->desktop_devices = sl_audio_list_desktop ();

  labels = g_new0 (const char *, self->mics->len + 1);
  for (guint i = 0; i < self->mics->len; i++) {
    SlAudioDevice *dev = g_ptr_array_index (self->mics, i);

    labels[i] = dev->description;
  }
  model = gtk_string_list_new (self->mics->len ? labels : NULL);
  self->updating_ui = TRUE;
  gtk_drop_down_set_model (GTK_DROP_DOWN (self->mic_combo), G_LIST_MODEL (model));
  g_object_unref (model);
  g_free (labels);

  labels = g_new0 (const char *, self->desktop_devices->len + 1);
  for (guint i = 0; i < self->desktop_devices->len; i++) {
    SlAudioDevice *dev = g_ptr_array_index (self->desktop_devices, i);

    labels[i] = dev->description;
  }
  model = gtk_string_list_new (self->desktop_devices->len ? labels : NULL);
  gtk_drop_down_set_model (GTK_DROP_DOWN (self->desktop_combo), G_LIST_MODEL (model));
  g_object_unref (model);
  g_free (labels);

  /* Pick defaults if config is empty or stale. */
  if (!self->config->mic_device || !*self->config->mic_device) {
    g_free (self->config->mic_device);
    self->config->mic_device = sl_audio_default_source ();
  }
  if (!self->config->desktop_device || !*self->config->desktop_device) {
    g_free (self->config->desktop_device);
    self->config->desktop_device = sl_audio_default_monitor ();
  }

  for (guint i = 0; self->mics && i < self->mics->len; i++) {
    SlAudioDevice *dev = g_ptr_array_index (self->mics, i);

    if (g_strcmp0 (dev->name, self->config->mic_device) == 0) {
      gtk_drop_down_set_selected (GTK_DROP_DOWN (self->mic_combo), i);
      break;
    }
  }
  for (guint i = 0; self->desktop_devices && i < self->desktop_devices->len; i++) {
    SlAudioDevice *dev = g_ptr_array_index (self->desktop_devices, i);

    if (g_strcmp0 (dev->name, self->config->desktop_device) == 0) {
      gtk_drop_down_set_selected (GTK_DROP_DOWN (self->desktop_combo), i);
      break;
    }
  }
  self->updating_ui = FALSE;
}

/* ------------------------------------------------------------------ */
/* Engine callbacks                                                    */
/* ------------------------------------------------------------------ */

static void
start_test_timer (SlWindow *self, guint seconds);
static void
stop_test_timer (SlWindow *self);

static void
engine_state_cb (SlEngine *engine, SlEngineState state, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) engine;
  if (self->closing)
    return;

  switch (state) {
  case SL_ENGINE_IDLE: {
    gboolean was_test = self->test_active;

    set_status (self, "Siap", TALLY_IDLE);
    self->live_active = FALSE;
    self->test_active = FALSE;
    stop_test_timer (self);
    if (was_test && self->test_path) {
      g_autofree char *msg = g_strdup_printf ("Tes lokal selesai. Rekaman tersimpan: %s",
                                              self->test_path);

      show_notice (self, msg);
    }
    self->requested_mode = SL_ENGINE_MODE_PREVIEW;
    schedule_preview_restart (self);
    break;
  }
  case SL_ENGINE_STARTING:
    set_status (self, "Menyiapkan pipeline...", TALLY_BUSY);
    break;
  case SL_ENGINE_PREVIEW: {
    g_autofree char *label =
        g_strdup_printf ("Pratinjau \u00b7 %dx%d", self->config->width, self->config->height);

    set_status (self, label, TALLY_PREVIEW);
    self->live_active = FALSE;
    self->test_active = FALSE;
    show_notice (self, NULL);
    break;
  }
  case SL_ENGINE_LIVE: {
    g_autofree char *label =
        g_strdup_printf ("LIVE \u00b7 %dx%d", self->config->width, self->config->height);

    set_status (self, label, TALLY_LIVE);
    self->live_active = TRUE;
    self->test_active = FALSE;
    show_error (self, NULL);
    break;
  }
  case SL_ENGINE_TEST: {
    g_autofree char *label =
        g_strdup_printf ("Tes lokal \u00b7 %dx%d", self->config->width, self->config->height);

    set_status (self, label, TALLY_BUSY);
    self->test_active = TRUE;
    self->live_active = FALSE;
    start_test_timer (self, 10);
    break;
  }
  case SL_ENGINE_STOPPING:
    set_status (self, "Menghentikan...", TALLY_BUSY);
    break;
  }
  update_controls (self);
}

static void
engine_error_cb (SlEngine *engine, const char *message, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) engine;
  if (self->closing)
    return;
  self->suppress_auto_preview = TRUE;
  self->live_active = FALSE;
  self->test_active = FALSE;
  stop_test_timer (self);
  set_status (self, "Gagal", TALLY_ERROR);
  show_error (self, message);
  show_notice (self, NULL);
  update_controls (self);
}

static void
engine_notice_cb (SlEngine *engine, const char *message, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) engine;
  if (self->closing)
    return;
  show_notice (self, message);
}

/* ------------------------------------------------------------------ */
/* Tick: stats + meters                                                */
/* ------------------------------------------------------------------ */

static void
set_meter (GtkWidget *bar, double db)
{
  double v = (db + 60.0) / 60.0;

  if (v < 0.0)
    v = 0.0;
  if (v > 1.0)
    v = 1.0;
  gtk_level_bar_set_value (GTK_LEVEL_BAR (bar), v);
}

static gboolean
tick_cb (gpointer data)
{
  SlWindow *self = data;
  SlEngineStats stats;
  SlEngineState state;
  g_autofree char *text = NULL;

  sl_engine_sample_stats (self->engine, &stats);
  state = sl_engine_get_state (self->engine);

  text = g_strdup_printf ("%u", stats.fps);
  gtk_label_set_text (GTK_LABEL (self->stat_fps), text);
  text = g_strdup_printf ("%u kbps", stats.kbps);
  gtk_label_set_text (GTK_LABEL (self->stat_bitrate), text);
  text = g_strdup_printf ("%llu", (unsigned long long) stats.dropped);
  gtk_label_set_text (GTK_LABEL (self->stat_dropped), text);
  text = g_strdup_printf ("%.1f%%", sl_process_cpu_percent ());
  gtk_label_set_text (GTK_LABEL (self->stat_cpu), text);
  text = g_strdup_printf ("%lld MB", (long long) (sl_process_rss_kb () / 1024));
  gtk_label_set_text (GTK_LABEL (self->stat_memory), text);

  if (stats.encoder_label[0]) {
    text = g_strdup_printf ("%s (%s)", stats.encoder_label,
                            stats.hardware ? "hardware" : "software");
    gtk_label_set_text (GTK_LABEL (self->stat_encoder), text);
  } else {
    gtk_label_set_text (GTK_LABEL (self->stat_encoder), "-");
  }

  if ((state == SL_ENGINE_LIVE || state == SL_ENGINE_TEST) && stats.master_db > -89.0) {
    text = g_strdup_printf ("Mic %.0f dB  Desktop %.0f dB", stats.mic_db, stats.desktop_db);
  } else {
    text = g_strdup ("-");
  }
  gtk_label_set_text (GTK_LABEL (self->stat_audio), text);

  if (stats.duration_ms > 0) {
    guint64 secs = (guint64) (stats.duration_ms / 1000);

    text = g_strdup_printf ("%02llu:%02llu:%02llu", (unsigned long long) (secs / 3600),
                            (unsigned long long) ((secs / 60) % 60),
                            (unsigned long long) (secs % 60));
    gtk_label_set_text (GTK_LABEL (self->stat_duration), text);
  } else {
    gtk_label_set_text (GTK_LABEL (self->stat_duration), "00:00:00");
  }

  set_meter (self->mic_meter, stats.mic_db);
  set_meter (self->desktop_meter, stats.desktop_db);
  set_meter (self->master_meter, stats.master_db);
  return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------------ */
/* Portal flow                                                         */
/* ------------------------------------------------------------------ */

typedef struct {
  SlWindow *self;
  SlEngineMode mode;
  PendingAction action;
} PortalWait;

static void
on_portal_fd_ready (SlPortal *portal, int pw_fd, guint32 node_id, GError *error,
                    gpointer user_data)
{
  PortalWait *wait = user_data;
  SlWindow *self = wait->self;
  SlEngineMode mode = wait->mode;
  PendingAction action = wait->action;

  (void) portal;
  g_free (wait);

  if (self->closing) {
    if (pw_fd >= 0)
      close (pw_fd);
    return;
  }
  self->portal_pending = FALSE;
  self->pending_action = PENDING_NONE;

  if (error) {
    if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
      set_status (self, "Gagal", TALLY_ERROR);
      show_error (self, error->message);
    } else {
      set_status (self, "Siap", TALLY_IDLE);
      show_error (self, error->message);
    }
    update_source_ui (self);
    update_controls (self);
    return;
  }

  self->suppress_auto_preview = FALSE;
  show_error (self, NULL);
  update_source_ui (self);
  update_controls (self);

  if (action == PENDING_LIVE || action == PENDING_TEST || action == PENDING_PROMPT) {
    /* The stream is starting now: drop whatever pipeline was running. */
    if (action == PENDING_PROMPT)
      mode = SL_ENGINE_MODE_PREVIEW;
    stop_test_timer (self);
    if (sl_engine_get_state (self->engine) != SL_ENGINE_IDLE)
      sl_engine_stop (self->engine);
    self->live_active = FALSE;
    self->test_active = FALSE;
    show_notice (self, NULL);
  }
  start_pipeline_mode (self, mode, pw_fd, node_id, sl_portal_get_serial (portal));
}

static GDBusConnection *
ensure_bus (SlWindow *self)
{
  g_autoptr (GError) error = NULL;

  if (self->bus)
    return self->bus;
  self->bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error);
  if (!self->bus)
    show_error (self, error ? error->message : "Tidak dapat terhubung ke sesi D-Bus");
  return self->bus;
}

static SlPortal *
ensure_portal (SlWindow *self)
{
  if (self->portal)
    return self->portal;
  if (!ensure_bus (self))
    return NULL;
  self->portal = sl_portal_new (self->bus);
  if (!self->portal)
    show_error (self, "Portal screen capture (xdg-desktop-portal) tidak tersedia di sistem ini");
  return self->portal;
}

static void
request_portal_prompt (SlWindow *self, PendingAction action, SlEngineMode mode)
{
  SlPortal *portal = ensure_portal (self);

  if (!portal)
    return;

  self->portal_pending = TRUE;
  self->pending_action = action;
  self->requested_mode = mode;
  set_status (self, "Menunggu izin screen capture...", TALLY_BUSY);
  update_controls (self);

  PortalWait *wait = g_new0 (PortalWait, 1);

  wait->self = self;
  wait->mode = mode;
  wait->action = action;
  sl_portal_start (portal, self->config->source,
                   self->portal_parent ? self->portal_parent : "", on_portal_fd_ready, wait);
}

static void
on_portal_clicked (GtkButton *btn, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) btn;
  collect_config_from_widgets (self);
  if (self->config->source != SL_SOURCE_SCREEN && self->config->source != SL_SOURCE_WINDOW) {
    show_error (self, "Pilih sumber Layar atau Jendela terlebih dahulu");
    return;
  }
  if (!sl_session_is_wayland ()) {
    show_error (self, "Portal screen capture hanya dipakai pada sesi Wayland");
    return;
  }
  if (self->portal_pending)
    return;

  show_error (self, NULL);
  /* Re-picking: stop the old pipeline first so its portal fd is released. */
  if (sl_engine_get_state (self->engine) != SL_ENGINE_IDLE)
    sl_engine_stop (self->engine);
  request_portal_prompt (self, PENDING_PROMPT, SL_ENGINE_MODE_PREVIEW);
}

static void
ensure_portal_then_start (SlWindow *self, SlEngineMode mode)
{
  PendingAction action;

  if (mode == SL_ENGINE_MODE_LIVE)
    action = PENDING_LIVE;
  else if (mode == SL_ENGINE_MODE_TEST)
    action = PENDING_TEST;
  else
    action = PENDING_PREVIEW;

  if (sl_session_is_wayland () &&
      (self->config->source == SL_SOURCE_SCREEN || self->config->source == SL_SOURCE_WINDOW)) {
    SlPortal *portal = ensure_portal (self);

    if (!portal) {
      set_status (self, "Gagal", TALLY_ERROR);
      return;
    }
    if (self->portal_pending)
      return;
    if (sl_portal_has_session (portal)) {
      PortalWait *wait = g_new0 (PortalWait, 1);

      self->portal_pending = TRUE;
      self->pending_action = action;
      self->requested_mode = mode;
      wait->self = self;
      wait->mode = mode;
      wait->action = PENDING_NONE;
      sl_portal_reopen_remote (portal, on_portal_fd_ready, wait);
      update_controls (self);
      return;
    }
    if (action == PENDING_PREVIEW) {
      /* Never auto-prompt for preview. */
      update_controls (self);
      return;
    }
    request_portal_prompt (self, action, mode);
    return;
  }

  start_pipeline_mode (self, mode, -1, 0, 0);
}

/* ------------------------------------------------------------------ */
/* Start/stop logic                                                    */
/* ------------------------------------------------------------------ */

static gboolean
preflight_check (SlWindow *self, SlEngineMode mode)
{
  SlConfig *cfg = self->config;
  const char *key;

  switch (cfg->source) {
  case SL_SOURCE_WEBCAM:
    if (!cfg->webcam_device || !*cfg->webcam_device) {
      show_error (self, "Pilih perangkat kamera terlebih dahulu");
      return FALSE;
    }
    if (!g_file_test (cfg->webcam_device, G_FILE_TEST_EXISTS)) {
      g_autofree char *msg = g_strdup_printf (
          "Kamera tidak ditemukan (%s). Hubungkan kamera lalu pilih perangkatnya.", cfg->webcam_device);

      show_error (self, msg);
      return FALSE;
    }
    break;
  case SL_SOURCE_WINDOW:
    if (!sl_session_is_wayland () && (!cfg->window_xid || !*cfg->window_xid)) {
      show_error (self, "Jendela belum dipilih");
      return FALSE;
    }
    break;
  case SL_SOURCE_SCREEN:
  case SL_SOURCE_TEST:
    break;
  }

  if (mode != SL_ENGINE_MODE_LIVE)
    return TRUE;

  {
    g_autofree char *err = NULL;

    if (!sl_rtmp_url_valid (cfg->rtmp_url, &err)) {
      show_error (self, err);
      return FALSE;
    }
    key = gtk_editable_get_text (GTK_EDITABLE (self->streamkey_entry));
    if (!sl_stream_key_valid (key, &err)) {
      show_error (self, err);
      return FALSE;
    }
  }
  return TRUE;
}

static void
stop_test_timer (SlWindow *self)
{
  if (self->test_timer_id) {
    g_source_remove (self->test_timer_id);
    self->test_timer_id = 0;
  }
}

static void
on_test_limit_reached (SlWindow *self)
{
  if (!self->test_active)
    return;
  set_status (self, "Menyelesaikan rekaman tes...", TALLY_BUSY);
  sl_engine_stop (self->engine);
}

static gboolean
test_timer_cb (gpointer data)
{
  SlWindow *self = data;
  g_autofree char *text = NULL;

  if (!self->test_active) {
    self->test_timer_id = 0;
    return G_SOURCE_REMOVE;
  }
  if (self->test_remaining > 0) {
    self->test_remaining--;
    text = g_strdup_printf ("Merekam tes lokal... sisa %u detik", self->test_remaining);
    show_notice (self, text);
    if (self->test_remaining == 0)
      on_test_limit_reached (self);
    return G_SOURCE_CONTINUE;
  }
  self->test_timer_id = 0;
  return G_SOURCE_REMOVE;
}

static void
start_test_timer (SlWindow *self, guint seconds)
{
  g_autofree char *text = NULL;

  stop_test_timer (self);
  self->test_remaining = seconds;
  if (seconds == 0)
    return;
  text = g_strdup_printf ("Merekam tes lokal... sisa %u detik", seconds);
  show_notice (self, text);
  self->test_timer_id = g_timeout_add_seconds (1, test_timer_cb, self);
}

static void
fill_request_common (SlWindow *self, SlEngineRequest *req, SlEngineMode mode)
{
  const char *encoder_id = NULL;
  guint sel = gtk_drop_down_get_selected (GTK_DROP_DOWN (self->encoder_combo));

  if (self->encoder_ids && sel < self->encoder_count && strcmp (self->encoder_ids[sel], "auto") != 0)
    encoder_id = self->encoder_ids[sel];

  sl_engine_request_from_config (req, self->config, mode, "", encoder_id);
  g_free (req->test_output);
  req->test_output = NULL;
  req->mode = mode;
}

static gboolean
start_pipeline_mode (SlWindow *self, SlEngineMode mode, int portal_fd, guint32 portal_node,
                     guint64 portal_serial)
{
  SlEngineRequest req;
  g_autoptr (GError) error = NULL;
  g_autofree char *location = NULL;
  g_autofree char *test_path = NULL;
  gboolean ok;

  if (self->closing) {
    if (portal_fd >= 0)
      close (portal_fd);
    return FALSE;
  }
  if (sl_engine_get_state (self->engine) != SL_ENGINE_IDLE)
    sl_engine_stop (self->engine);

  collect_config_from_widgets (self);
  fill_request_common (self, &req, mode);
  req.portal_fd = portal_fd;
  req.portal_node = portal_node;
  req.portal_serial = portal_serial;

  if (mode == SL_ENGINE_MODE_LIVE) {
    location = sl_build_location (self->config->rtmp_url,
                                  gtk_editable_get_text (GTK_EDITABLE (self->streamkey_entry)));
    g_free (req.rtmp_url);
    req.rtmp_url = g_strdup (location);
  } else if (mode == SL_ENGINE_MODE_TEST) {
    test_path = sl_engine_default_test_path ();
    g_free (req.test_output);
    req.test_output = g_strdup (test_path);
    g_free (self->test_path);
    self->test_path = g_strdup (test_path);
  }

  self->requested_mode = mode;
  show_error (self, NULL);
  if (mode == SL_ENGINE_MODE_PREVIEW)
    show_notice (self, NULL);
  if (self->tick_id == 0)
    self->tick_id = g_timeout_add (200, tick_cb, self);

  ok = sl_engine_start (self->engine, &req, &error);
  if (!ok) {
    self->suppress_auto_preview = TRUE;
    if (self->preview_idle_id) {
      g_source_remove (self->preview_idle_id);
      self->preview_idle_id = 0;
    }
    set_status (self, "Gagal", TALLY_ERROR);
    show_error (self, error ? error->message : "Pipeline gagal dimulai");
  } else if (mode == SL_ENGINE_MODE_LIVE) {
    show_notice (self, "LIVE berjalan. Jangan tutup aplikasi sampai siaran selesai.");
  } else if (mode == SL_ENGINE_MODE_TEST && test_path) {
    g_autofree char *msg = g_strdup_printf ("Merekam tes lokal ke %s", test_path);

    show_notice (self, msg);
  }

  sl_engine_request_clear (&req);
  update_controls (self);
  return ok;
}

static void
continue_start (SlWindow *self, SlEngineMode mode)
{
  if (self->closing)
    return;

  stop_test_timer (self);
  if (sl_engine_get_state (self->engine) != SL_ENGINE_IDLE)
    sl_engine_stop (self->engine);
  self->suppress_auto_preview = FALSE;
  self->live_active = FALSE;
  self->test_active = FALSE;
  show_error (self, NULL);

  ensure_portal_then_start (self, mode);
}

static gboolean
preview_idle_cb (gpointer data)
{
  SlWindow *self = data;

  self->preview_idle_id = 0;
  maybe_start_preview (self);
  return G_SOURCE_REMOVE;
}

static void
schedule_preview_restart (SlWindow *self)
{
  if (self->closing)
    return;
  if (self->preview_idle_id == 0)
    self->preview_idle_id = g_idle_add (preview_idle_cb, self);
}

static void
maybe_start_preview (SlWindow *self)
{
  SlSourceType src;

  if (self->closing || self->suppress_auto_preview || !self->config->preview_enabled)
    return;
  if (self->live_active || self->test_active)
    return;
  if (sl_engine_get_state (self->engine) != SL_ENGINE_IDLE)
    return;

  collect_config_from_widgets (self);
  src = self->config->source;

  if (src == SL_SOURCE_WEBCAM) {
    if (!self->config->webcam_device || !*self->config->webcam_device)
      return;
    if (!g_file_test (self->config->webcam_device, G_FILE_TEST_EXISTS))
      return;
    start_pipeline_mode (self, SL_ENGINE_MODE_PREVIEW, -1, 0, 0);
  } else if (src == SL_SOURCE_TEST) {
    start_pipeline_mode (self, SL_ENGINE_MODE_PREVIEW, -1, 0, 0);
  } else if (src == SL_SOURCE_SCREEN || src == SL_SOURCE_WINDOW) {
    if (sl_session_is_wayland ()) {
      if (!portal_session_active (self) || self->portal_pending)
        return;
      ensure_portal_then_start (self, SL_ENGINE_MODE_PREVIEW);
    } else {
      if (src == SL_SOURCE_WINDOW && (!self->config->window_xid || !*self->config->window_xid))
        return;
      start_pipeline_mode (self, SL_ENGINE_MODE_PREVIEW, -1, 0, 0);
    }
  }
}

static void
restart_preview (SlWindow *self)
{
  if (self->closing || self->live_active || self->test_active)
    return;
  self->suppress_auto_preview = FALSE;
  if (sl_engine_get_state (self->engine) != SL_ENGINE_IDLE)
    sl_engine_stop (self->engine);
  schedule_preview_restart (self);
}

static void
stop_all (SlWindow *self)
{
  stop_test_timer (self);
  if (sl_engine_get_state (self->engine) != SL_ENGINE_IDLE)
    sl_engine_stop (self->engine);
  show_error (self, NULL);
  update_controls (self);
}

static void
on_stop_clicked (GtkButton *btn, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) btn;
  self->suppress_auto_preview = FALSE;
  stop_all (self);
  schedule_preview_restart (self);
}

typedef struct {
  SlWindow *self;
  SlEngineMode mode;
} ConfirmStart;

static void
on_live_confirm_choice (GObject *source, GAsyncResult *res, gpointer user_data)
{
  ConfirmStart *cs = user_data;
  SlWindow *self = cs->self;
  g_autoptr (GError) error = NULL;
  int choice = gtk_alert_dialog_choose_finish (GTK_ALERT_DIALOG (source), res, &error);

  if (!self->closing && choice == 1)
    continue_start (self, cs->mode);
  g_free (cs);
}

static void
on_start_live_clicked (GtkButton *btn, gpointer user_data)
{
  SlWindow *self = user_data;
  GtkAlertDialog *dialog;
  const char *buttons[] = {"Batal", "Mulai LIVE", NULL};
  g_autofree char *detail = NULL;
  ConfirmStart *cs;

  (void) btn;
  collect_config_from_widgets (self);
  if (!preflight_check (self, SL_ENGINE_MODE_LIVE))
    return;

  dialog = gtk_alert_dialog_new ("Mulai siaran LIVE?");
  detail = g_strdup_printf (
      "Siaran akan dikirim ke %s memakai stream key di kolom input. Pastikan keduanya berasal "
      "dari TikTok LIVE Center.",
      self->config->rtmp_url ? self->config->rtmp_url : "");
  gtk_alert_dialog_set_detail (dialog, detail);
  gtk_alert_dialog_set_buttons (dialog, buttons);
  gtk_alert_dialog_set_cancel_button (dialog, 0);
  gtk_alert_dialog_set_default_button (dialog, 1);

  cs = g_new0 (ConfirmStart, 1);
  cs->self = self;
  cs->mode = SL_ENGINE_MODE_LIVE;
  gtk_alert_dialog_choose (dialog, GTK_WINDOW (self->window), NULL, on_live_confirm_choice, cs);
  g_object_unref (dialog);
}

static void
on_start_test_clicked (GtkButton *btn, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) btn;
  collect_config_from_widgets (self);
  if (!preflight_check (self, SL_ENGINE_MODE_TEST))
    return;
  continue_start (self, SL_ENGINE_MODE_TEST);
}

/* ------------------------------------------------------------------ */
/* Window construction                                                 */
/* ------------------------------------------------------------------ */

static void
on_source_changed (GObject *obj, GParamSpec *pspec, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) obj;
  (void) pspec;
  if (self->updating_ui)
    return;
  collect_config_from_widgets (self);
  schedule_autosave (self);
  update_source_ui (self);
  update_controls (self);
  restart_preview (self);
}

static void
on_fit_crop_toggled (GtkCheckButton *btn, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) btn;
  if (self->updating_ui)
    return;
  collect_config_from_widgets (self);
  schedule_autosave (self);
  restart_preview (self);
}

static void
update_source_ui (SlWindow *self)
{
  SlSourceType src = self->config->source;
  gboolean wayland = sl_session_is_wayland ();
  gboolean active = portal_session_active (self);

  if (self->portal_box) {
    gboolean show = wayland && (src == SL_SOURCE_SCREEN || src == SL_SOURCE_WINDOW);

    gtk_widget_set_visible (self->portal_box, show);
    if (show) {
      gtk_button_set_label (GTK_BUTTON (self->portal_button),
                            active ? "Pilih ulang layar atau jendela" : "Berikan izin capture");
      gtk_label_set_text (GTK_LABEL (self->portal_info),
                          active ? "Izin screen capture aktif untuk sesi ini."
                                 : "Izin screen capture belum diberikan.");
    }
  }

  if (self->source_stack) {
    const char *page = sl_source_type_name (src);

    gtk_stack_set_visible_child_name (GTK_STACK (self->source_stack), page);
  }
  if (self->screen_hint) {
    gtk_label_set_text (
        GTK_LABEL (self->screen_hint),
        wayland ? (active ? "Izin capture aktif. Tekan \"Pilih ulang\" untuk mengganti layar."
                          : "Tekan \"Berikan izin capture\" lalu pilih layar yang ingin dibagikan.")
                : "Menangkap seluruh layar melalui X11.");
  }
  if (self->window_hint) {
    gtk_label_set_text (
        GTK_LABEL (self->window_hint),
        wayland ? (active ? "Izin capture aktif. Tekan \"Pilih ulang\" untuk mengganti jendela."
                          : "Tekan \"Berikan izin capture\" lalu pilih jendela yang ingin "
                            "dibagikan.")
                : "Pilih jendela yang akan ditangkap (X11):");
  }
  if (self->x11_box)
    gtk_widget_set_visible (self->x11_box, !wayland);
}

static void
update_controls (SlWindow *self)
{
  SlEngineState state = sl_engine_get_state (self->engine);
  gboolean starting = state == SL_ENGINE_STARTING;
  gboolean streaming = state == SL_ENGINE_LIVE || state == SL_ENGINE_TEST ||
                       (starting && (self->requested_mode == SL_ENGINE_MODE_LIVE ||
                                     self->requested_mode == SL_ENGINE_MODE_TEST));
  gboolean busy = starting || self->portal_pending;
  gboolean visual_active = state == SL_ENGINE_PREVIEW || state == SL_ENGINE_LIVE ||
                           state == SL_ENGINE_TEST;
  gboolean show_placeholder = !visual_active;

  if (self->closing)
    return;

  gtk_widget_set_sensitive (self->start_button, !streaming && !busy);
  gtk_widget_set_sensitive (self->test_button, !streaming && !busy);
  gtk_widget_set_visible (self->stop_button, streaming);
  gtk_widget_set_sensitive (self->stop_button, streaming);

  gtk_widget_set_sensitive (self->server_entry, !streaming);
  gtk_widget_set_sensitive (self->streamkey_entry, !streaming);
  gtk_widget_set_sensitive (self->source_combo, !streaming);
  gtk_widget_set_sensitive (self->webcam_device_combo, !streaming);
  gtk_widget_set_sensitive (self->webcam_mode_combo, !streaming);
  gtk_widget_set_sensitive (self->refresh_webcam_button, !streaming);
  gtk_widget_set_sensitive (self->x11_window_combo, !streaming);
  gtk_widget_set_sensitive (self->refresh_window_button, !streaming);
  gtk_widget_set_sensitive (self->portal_button, !streaming && !self->portal_pending);
  gtk_widget_set_sensitive (self->resolution_combo, !streaming);
  gtk_widget_set_sensitive (self->fps_combo, !streaming);
  gtk_widget_set_sensitive (self->bitrate_scale, !streaming);
  gtk_widget_set_sensitive (self->encoder_combo, !streaming);
  gtk_widget_set_sensitive (self->fit_crop_check, !streaming);
  gtk_widget_set_sensitive (self->mic_combo, !streaming);
  gtk_widget_set_sensitive (self->desktop_combo, !streaming);

  if (self->preview_placeholder) {
    const char *text = "Preview belum aktif";

    if (self->portal_pending)
      text = "Menunggu izin screen capture...";
    else if (starting)
      text = "Menyiapkan pipeline...";
    else if (source_is_wayland_capture (self) && !portal_session_active (self))
      text = "Berikan izin capture untuk memulai pratinjau";
    else if (self->config->source == SL_SOURCE_WEBCAM && !has_capture_source (self))
      text = "Kamera tidak ditemukan";

    gtk_label_set_text (GTK_LABEL (self->preview_placeholder), text);
    gtk_widget_set_visible (self->preview_placeholder, show_placeholder);
  }
}

static GtkWidget *
page_new (void)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  gtk_widget_set_margin_start (box, 16);
  gtk_widget_set_margin_end (box, 16);
  gtk_widget_set_margin_top (box, 8);
  gtk_widget_set_margin_bottom (box, 16);
  return box;
}

static GtkWidget *
build_connection_page (SlWindow *self)
{
  GtkWidget *box = page_new ();
  GtkWidget *masked_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *masked_title = label_new ("Di memori", "sl-field-label");

  self->server_entry = gtk_entry_new ();
  gtk_entry_set_placeholder_text (GTK_ENTRY (self->server_entry),
                                  "rtmp://... dari TikTok LIVE Center");
  self->streamkey_entry = gtk_password_entry_new ();
  gtk_password_entry_set_show_peek_icon (GTK_PASSWORD_ENTRY (self->streamkey_entry), FALSE);
  gtk_editable_set_text (GTK_EDITABLE (self->streamkey_entry), "");
  self->streamkey_masked = label_new ("", "sl-value");
  self->title_entry = gtk_entry_new ();
  gtk_entry_set_placeholder_text (GTK_ENTRY (self->title_entry), "Catatan pribadi");

  gtk_widget_set_hexpand (self->streamkey_masked, TRUE);
  gtk_label_set_xalign (GTK_LABEL (self->streamkey_masked), 1.0f);
  gtk_box_append (GTK_BOX (masked_row), masked_title);
  gtk_box_append (GTK_BOX (masked_row), self->streamkey_masked);
  gtk_widget_set_margin_bottom (masked_row, 16);

  gtk_box_append (GTK_BOX (box),
                  field_new ("URL server", self->server_entry));
  gtk_box_append (GTK_BOX (box), field_new ("Stream key", self->streamkey_entry));
  gtk_box_append (GTK_BOX (box), masked_row);
  gtk_box_append (GTK_BOX (box), field_new ("Judul LIVE (catatan)", self->title_entry));
  gtk_box_append (GTK_BOX (box),
                  hint_label_new ("Judul tidak dikirim ke TikTok. Stream key hanya disimpan di "
                                  "memori, tidak ditulis ke log, dan tidak disimpan ke disk."));

  g_signal_connect (self->streamkey_entry, "changed", G_CALLBACK (on_streamkey_changed), self);
  g_signal_connect (self->server_entry, "changed", G_CALLBACK (on_generic_changed), self);
  return box;
}

static GtkWidget *
build_video_page (SlWindow *self)
{
  GtkWidget *box = page_new ();
  GtkWidget *bitrate_head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *bitrate_label = label_new ("Bitrate video", "sl-field-label");
  const char *res_labels[] = {
      "720 x 1280 (9:16)",
      "1080 x 1920 (9:16)",
      "1280 x 720 (16:9)",
      "1920 x 1080 (16:9)",
      NULL,
  };
  const char *fps_labels[] = {"25 fps", "30 fps", "60 fps", NULL};
  const char *fit_text = "Potong agar memenuhi bingkai";

  gtk_widget_set_hexpand (bitrate_label, TRUE);
  gtk_label_set_ellipsize (GTK_LABEL (bitrate_label), PANGO_ELLIPSIZE_END);
  self->bitrate_value = label_new ("", "sl-value");
  gtk_label_set_xalign (GTK_LABEL (self->bitrate_value), 1.0f);
  gtk_box_append (GTK_BOX (bitrate_head), bitrate_label);
  gtk_box_append (GTK_BOX (bitrate_head), self->bitrate_value);
  gtk_widget_set_margin_bottom (bitrate_head, 4);

  self->bitrate_scale = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 500, 12000, 100);
  gtk_scale_set_draw_value (GTK_SCALE (self->bitrate_scale), FALSE);
  gtk_widget_set_hexpand (self->bitrate_scale, TRUE);
  gtk_widget_set_size_request (self->bitrate_scale, 120, -1);
  gtk_widget_set_margin_bottom (self->bitrate_scale, 4);
  self->bitrate_recommendation = hint_label_new ("");
  gtk_widget_set_margin_bottom (self->bitrate_recommendation, 16);

  self->resolution_combo = combo_new (res_labels);
  self->fps_combo = combo_new (fps_labels);
  gtk_drop_down_set_selected (GTK_DROP_DOWN (self->fps_combo), 1);
  {
    guint n = self->sysinfo->encoders->len;
    const char **labels = g_new0 (const char *, n + 2);

    labels[0] = "Otomatis";
    for (guint i = 0; i < n; i++) {
      const SlEncoderInfo *enc = g_ptr_array_index (self->sysinfo->encoders, i);

      labels[i + 1] = enc->label;
    }
    self->encoder_combo = combo_new (labels);
    g_free (labels);
  }
  self->encoder_note = hint_label_new ("");
  self->fit_crop_check = gtk_check_button_new_with_label (fit_text);

  gtk_box_append (GTK_BOX (box), field_new ("Resolusi", self->resolution_combo));
  gtk_box_append (GTK_BOX (box), field_new ("FPS", self->fps_combo));
  gtk_box_append (GTK_BOX (box), bitrate_head);
  gtk_box_append (GTK_BOX (box), self->bitrate_scale);
  gtk_box_append (GTK_BOX (box), self->bitrate_recommendation);
  gtk_box_append (GTK_BOX (box), field_new ("Encoder", self->encoder_combo));
  gtk_widget_set_margin_bottom (self->encoder_note, 16);
  gtk_box_append (GTK_BOX (box), self->encoder_note);
  gtk_widget_set_margin_bottom (self->fit_crop_check, 8);
  gtk_box_append (GTK_BOX (box), self->fit_crop_check);
  gtk_box_append (GTK_BOX (box),
                  hint_label_new ("Jika tidak dipotong, seluruh gambar ditampilkan dengan "
                                  "bingkai hitam."));

  g_signal_connect (self->resolution_combo, "notify::selected", G_CALLBACK (on_resolution_changed),
                    self);
  g_signal_connect (self->fps_combo, "notify::selected", G_CALLBACK (on_fps_changed), self);
  g_signal_connect (self->bitrate_scale, "value-changed", G_CALLBACK (on_bitrate_changed), self);
  g_signal_connect (self->encoder_combo, "notify::selected", G_CALLBACK (on_encoder_changed), self);
  g_signal_connect (self->fit_crop_check, "toggled", G_CALLBACK (on_fit_crop_toggled), self);
  return box;
}

static GtkWidget *
build_source_page (SlWindow *self)
{
  GtkWidget *box = page_new ();
  const char *source_labels[] = {"Kamera", "Layar", "Jendela", "Pola uji", NULL};
  GtkWidget *webcam_page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *screen_page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *window_page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *test_page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *webcam_heading = label_new ("Perangkat kamera", "sl-field-label");
  GtkWidget *remote_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);

  self->source_combo = combo_new (source_labels);
  self->source_stack = gtk_stack_new ();
  gtk_stack_set_vhomogeneous (GTK_STACK (self->source_stack), FALSE);
  gtk_stack_set_hhomogeneous (GTK_STACK (self->source_stack), TRUE);

  /* Wayland portal controls shared by screen and window sources. */
  self->portal_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  self->portal_button = gtk_button_new_with_label ("Berikan izin capture");
  gtk_widget_add_css_class (self->portal_button, "sl-secondary");
  self->portal_info = hint_label_new ("");
  gtk_box_append (GTK_BOX (self->portal_box), field_new ("Izin screen capture (Wayland)",
                                                         self->portal_button));
  gtk_box_append (GTK_BOX (self->portal_box), self->portal_info);
  gtk_widget_set_margin_bottom (self->portal_box, 16);
  g_signal_connect (self->portal_button, "clicked", G_CALLBACK (on_portal_clicked), self);

  /* Webcam page. */
  self->webcam_device_combo = combo_new (NULL);
  self->webcam_mode_combo = combo_new (NULL);
  self->refresh_webcam_button = gtk_button_new_with_label ("Muat ulang");
  gtk_widget_add_css_class (self->refresh_webcam_button, "sl-ghost");
  gtk_widget_set_hexpand (self->webcam_device_combo, TRUE);
  gtk_box_append (GTK_BOX (webcam_page), webcam_heading);
  gtk_widget_set_margin_bottom (webcam_heading, 4);
  gtk_box_append (GTK_BOX (remote_row), self->webcam_device_combo);
  gtk_box_append (GTK_BOX (remote_row), self->refresh_webcam_button);
  gtk_widget_set_margin_bottom (remote_row, 16);
  gtk_box_append (GTK_BOX (webcam_page), remote_row);
  gtk_box_append (GTK_BOX (webcam_page), field_new ("Resolusi kamera", self->webcam_mode_combo));

  /* Screen page. */
  self->screen_hint = hint_label_new ("");
  gtk_box_append (GTK_BOX (screen_page), self->screen_hint);

  /* Window page. */
  self->window_hint = hint_label_new ("");
  gtk_box_append (GTK_BOX (window_page), self->window_hint);
  gtk_widget_set_margin_bottom (self->window_hint, 8);
  self->x11_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  self->x11_window_combo = combo_new (NULL);
  self->refresh_window_button = gtk_button_new_with_label ("Muat ulang");
  gtk_widget_add_css_class (self->refresh_window_button, "sl-ghost");
  gtk_widget_set_hexpand (self->x11_window_combo, TRUE);
  gtk_box_append (GTK_BOX (self->x11_box), self->x11_window_combo);
  gtk_box_append (GTK_BOX (self->x11_box), self->refresh_window_button);
  gtk_box_append (GTK_BOX (window_page), self->x11_box);

  /* Test pattern page. */
  gtk_box_append (GTK_BOX (test_page),
                  hint_label_new ("Pola uji video dan nada audio. Berguna untuk memeriksa "
                                  "pipeline tanpa kamera."));

  gtk_stack_add_named (GTK_STACK (self->source_stack), webcam_page, "webcam");
  gtk_stack_add_named (GTK_STACK (self->source_stack), screen_page, "screen");
  gtk_stack_add_named (GTK_STACK (self->source_stack), window_page, "window");
  gtk_stack_add_named (GTK_STACK (self->source_stack), test_page, "test");

  gtk_box_append (GTK_BOX (box), field_new ("Sumber video", self->source_combo));
  gtk_box_append (GTK_BOX (box), self->portal_box);
  gtk_box_append (GTK_BOX (box), self->source_stack);

  g_signal_connect (self->source_combo, "notify::selected", G_CALLBACK (on_source_changed), self);
  g_signal_connect (self->webcam_device_combo, "notify::selected",
                    G_CALLBACK (on_webcam_device_changed), self);
  g_signal_connect (self->webcam_mode_combo, "notify::selected",
                    G_CALLBACK (on_webcam_mode_changed), self);
  g_signal_connect (self->refresh_webcam_button, "clicked",
                    G_CALLBACK (on_refresh_webcam_clicked), self);
  g_signal_connect (self->x11_window_combo, "notify::selected",
                    G_CALLBACK (on_window_combo_changed), self);
  g_signal_connect (self->refresh_window_button, "clicked",
                    G_CALLBACK (on_refresh_window_clicked), self);
  return box;
}

static void
add_meter_row (GtkWidget *box, const char *title, GtkWidget **bar_out)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *label = label_new (title, "sl-field-label");
  GtkWidget *bar = gtk_level_bar_new_for_interval (0.0, 1.0);

  gtk_widget_set_size_request (label, 72, -1);
  gtk_widget_set_hexpand (bar, TRUE);
  gtk_level_bar_set_value (GTK_LEVEL_BAR (bar), 0.0);
  gtk_box_append (GTK_BOX (row), label);
  gtk_box_append (GTK_BOX (row), bar);
  gtk_box_append (GTK_BOX (box), row);
  *bar_out = bar;
}

static GtkWidget *
build_audio_page (SlWindow *self)
{
  GtkWidget *box = page_new ();
  GtkWidget *levels_title = label_new ("Level audio", "sl-field-label");
  GtkWidget *levels = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);

  self->mic_combo = combo_new (NULL);
  self->desktop_combo = combo_new (NULL);
  self->mic_mute_check = gtk_check_button_new_with_label ("Bisukan mikrofon");
  self->desktop_mute_check = gtk_check_button_new_with_label ("Bisukan audio desktop");

  gtk_box_append (GTK_BOX (box), field_new ("Mikrofon", self->mic_combo));
  self->mic_slider = slider_row_new ("Volume mikrofon", self->config->mic_volume, 0.0, 2.0);
  self->mic_slider_box = self->mic_slider->box;
  gtk_box_append (GTK_BOX (box), self->mic_slider_box);
  g_signal_connect (self->mic_slider->scale, "value-changed",
                    G_CALLBACK (on_mic_volume_changed), self);
  gtk_widget_set_margin_bottom (self->mic_mute_check, 16);
  gtk_box_append (GTK_BOX (box), self->mic_mute_check);

  gtk_box_append (GTK_BOX (box), field_new ("Audio desktop (monitor)", self->desktop_combo));
  self->desktop_slider = slider_row_new ("Volume audio desktop", self->config->desktop_volume, 0.0,
                                         2.0);
  self->desktop_slider_box = self->desktop_slider->box;
  gtk_box_append (GTK_BOX (box), self->desktop_slider_box);
  g_signal_connect (self->desktop_slider->scale, "value-changed",
                    G_CALLBACK (on_desktop_volume_changed), self);
  gtk_widget_set_margin_bottom (self->desktop_mute_check, 16);
  gtk_box_append (GTK_BOX (box), self->desktop_mute_check);

  gtk_box_append (GTK_BOX (box), levels_title);
  gtk_widget_set_margin_bottom (levels_title, 8);
  add_meter_row (levels, "Mikrofon", &self->mic_meter);
  add_meter_row (levels, "Desktop", &self->desktop_meter);
  add_meter_row (levels, "Master", &self->master_meter);
  gtk_box_append (GTK_BOX (box), levels);

  g_signal_connect (self->mic_mute_check, "toggled", G_CALLBACK (on_mic_toggled), self);
  g_signal_connect (self->desktop_mute_check, "toggled", G_CALLBACK (on_desktop_toggled), self);
  return box;
}

typedef struct {
  SlWindow *self;
  GtkWidget *stack;
} TabSwitch;

static void
on_tab_toggled (GtkToggleButton *btn, gpointer user_data)
{
  TabSwitch *ts = user_data;

  if (!gtk_toggle_button_get_active (btn))
    return;
  const char *name = g_object_get_data (G_OBJECT (btn), "page");

  if (name)
    gtk_stack_set_visible_child_name (GTK_STACK (ts->stack), name);
}

static GtkWidget *
build_tabs (GtkWidget *stack)
{
  static const char *names[] = {"Koneksi", "Video", "Sumber", "Audio"};
  static const char *ids[] = {"conn", "video", "source", "audio"};
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 2);
  GtkWidget *first = NULL;
  TabSwitch *ts = g_new0 (TabSwitch, 1);

  ts->stack = stack;
  gtk_widget_add_css_class (row, "sl-tabs");
  gtk_widget_set_margin_start (row, 12);
  gtk_widget_set_margin_end (row, 12);
  gtk_widget_set_margin_top (row, 10);
  gtk_widget_set_margin_bottom (row, 10);

  for (gsize i = 0; i < G_N_ELEMENTS (names); i++) {
    GtkWidget *btn = gtk_toggle_button_new_with_label (names[i]);

    g_object_set_data (G_OBJECT (btn), "page", (gpointer) ids[i]);
    if (!first) {
      first = btn;
      gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (btn), TRUE);
    } else {
      gtk_toggle_button_set_group (GTK_TOGGLE_BUTTON (btn), GTK_TOGGLE_BUTTON (first));
    }
    g_signal_connect (btn, "toggled", G_CALLBACK (on_tab_toggled), ts);
    gtk_box_append (GTK_BOX (row), btn);
  }
  return row;
}

static GtkWidget *
build_side_panel (SlWindow *self)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *switcher;
  GtkWidget *stack;
  GtkWidget *pages[4];

  gtk_widget_add_css_class (box, "sl-side");
  gtk_widget_set_size_request (box, 300, -1);
  self->side_panel = box;

  stack = gtk_stack_new ();
  gtk_widget_set_vexpand (stack, TRUE);
  gtk_stack_set_vhomogeneous (GTK_STACK (stack), FALSE);

  pages[0] = build_connection_page (self);
  pages[1] = build_video_page (self);
  pages[2] = build_source_page (self);
  pages[3] = build_audio_page (self);
  for (gsize i = 0; i < G_N_ELEMENTS (pages); i++) {
    GtkWidget *scrolled = gtk_scrolled_window_new ();

    gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scrolled), GTK_POLICY_NEVER,
                                    GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scrolled), pages[i]);
    pages[i] = scrolled;
  }
  gtk_stack_add_titled (GTK_STACK (stack), pages[0], "conn", "Koneksi");
  gtk_stack_add_titled (GTK_STACK (stack), pages[1], "video", "Video");
  gtk_stack_add_titled (GTK_STACK (stack), pages[2], "source", "Sumber");
  gtk_stack_add_titled (GTK_STACK (stack), pages[3], "audio", "Audio");

  switcher = build_tabs (stack);
  gtk_box_append (GTK_BOX (box), switcher);
  gtk_box_append (GTK_BOX (box), stack);
  return box;
}

static void
build_stats_bar (SlWindow *self, GtkWidget *root)
{
  static const char *names[] = {"FPS", "Bitrate", "Dropped", "CPU",
                                "RAM", "Encoder", "Audio", "Durasi"};
  GtkWidget *grid = gtk_grid_new ();
  GtkWidget **values[] = {&self->stat_fps,       &self->stat_bitrate, &self->stat_dropped,
                          &self->stat_cpu,       &self->stat_memory,  &self->stat_encoder,
                          &self->stat_audio,     &self->stat_duration};

  gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 12);
  gtk_grid_set_row_spacing (GTK_GRID (grid), 12);
  gtk_widget_add_css_class (grid, "sl-stats");
  gtk_widget_set_margin_start (grid, 12);
  gtk_widget_set_margin_end (grid, 12);
  gtk_widget_set_margin_bottom (grid, 16);
  gtk_widget_set_margin_top (grid, 12);
  self->stats_grid = grid;

  for (gsize i = 0; i < G_N_ELEMENTS (names); i++) {
    GtkWidget *cell = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *name = label_new (names[i], "sl-stat-name");
    GtkWidget *value = label_new ("-", "sl-stat-value");

    gtk_label_set_ellipsize (GTK_LABEL (value), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars (GTK_LABEL (value), 16);
    gtk_widget_set_halign (value, GTK_ALIGN_FILL);
    gtk_widget_set_hexpand (value, TRUE);
    gtk_box_append (GTK_BOX (cell), name);
    gtk_box_append (GTK_BOX (cell), value);
    gtk_grid_attach (GTK_GRID (grid), cell, (int) (i % 4), (int) (i / 4), 1, 1);
    *values[i] = value;
  }
  gtk_box_append (GTK_BOX (root), grid);
}

static GtkWidget *
build_stage (SlWindow *self)
{
  GtkWidget *stage = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *overlay = gtk_overlay_new ();
  GtkWidget *picture = sl_preview_get_widget (self->preview);

  gtk_widget_add_css_class (stage, "sl-stage");
  gtk_widget_set_hexpand (stage, TRUE);
  gtk_widget_set_vexpand (stage, TRUE);
  gtk_widget_set_margin_start (stage, 12);
  gtk_widget_set_margin_end (stage, 12);
  gtk_widget_set_margin_top (stage, 12);

  gtk_widget_set_halign (overlay, GTK_ALIGN_FILL);
  gtk_widget_set_valign (overlay, GTK_ALIGN_FILL);
  gtk_widget_set_hexpand (overlay, TRUE);
  gtk_widget_set_vexpand (overlay, TRUE);

  self->preview_placeholder = label_new ("Preview belum aktif", "sl-preview-empty");
  gtk_label_set_xalign (GTK_LABEL (self->preview_placeholder), 0.5f);
  gtk_widget_set_halign (self->preview_placeholder, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (self->preview_placeholder, GTK_ALIGN_CENTER);

  gtk_overlay_set_child (GTK_OVERLAY (overlay), picture);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), self->preview_placeholder);
  gtk_widget_set_size_request (overlay, 120, 200);
  gtk_box_append (GTK_BOX (stage), overlay);
  self->stage = stage;
  self->stage_overlay = overlay;
  return stage;
}

static GtkWidget *
build_header (SlWindow *self, GtkWidget *root)
{
  GtkWidget *header = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *title_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
  GtkWidget *actions = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *messages = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);

  gtk_widget_add_css_class (header, "sl-header");
  gtk_widget_set_margin_start (header, 20);
  gtk_widget_set_margin_end (header, 20);
  gtk_widget_set_margin_top (header, 16);
  gtk_widget_set_margin_bottom (header, 4);

  self->header_dot = label_new ("\u25cf", "sl-dot");
  gtk_label_set_yalign (GTK_LABEL (self->header_dot), 0.5f);
  self->status_label = label_new ("Siap", "sl-status");
  gtk_label_set_ellipsize (GTK_LABEL (self->status_label), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (self->status_label, TRUE);

  gtk_box_append (GTK_BOX (title_box), self->header_dot);
  gtk_box_append (GTK_BOX (title_box), self->status_label);
  gtk_widget_set_hexpand (title_box, TRUE);

  self->test_button = gtk_button_new_with_label ("Tes lokal");
  self->stop_button = gtk_button_new_with_label ("Hentikan");
  self->start_button = gtk_button_new_with_label ("Mulai LIVE");
  gtk_widget_add_css_class (self->start_button, "sl-primary");
  gtk_widget_add_css_class (self->stop_button, "sl-danger");
  gtk_widget_add_css_class (self->test_button, "sl-ghost");
  gtk_widget_set_visible (self->stop_button, FALSE);

  g_signal_connect (self->test_button, "clicked", G_CALLBACK (on_start_test_clicked), self);
  g_signal_connect (self->stop_button, "clicked", G_CALLBACK (on_stop_clicked), self);
  g_signal_connect (self->start_button, "clicked", G_CALLBACK (on_start_live_clicked), self);

  gtk_box_append (GTK_BOX (actions), self->test_button);
  gtk_box_append (GTK_BOX (actions), self->stop_button);
  gtk_box_append (GTK_BOX (actions), self->start_button);
  gtk_box_append (GTK_BOX (header), title_box);
  gtk_box_append (GTK_BOX (header), actions);

  self->error_label = label_new ("", "sl-error");
  gtk_label_set_wrap (GTK_LABEL (self->error_label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (self->error_label), PANGO_WRAP_WORD_CHAR);
  gtk_widget_set_visible (self->error_label, FALSE);
  self->notice_label = label_new ("", "sl-notice");
  gtk_label_set_ellipsize (GTK_LABEL (self->notice_label), PANGO_ELLIPSIZE_END);
  gtk_widget_set_visible (self->notice_label, FALSE);
  gtk_box_append (GTK_BOX (messages), self->error_label);
  gtk_box_append (GTK_BOX (messages), self->notice_label);
  gtk_widget_set_margin_start (messages, 20);
  gtk_widget_set_margin_end (messages, 20);
  gtk_widget_set_margin_bottom (messages, 8);

  gtk_box_append (GTK_BOX (root), header);
  gtk_box_append (GTK_BOX (root), messages);
  return header;
}

/* ------------------------------------------------------------------ */
/* Close handling                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
  SlWindow *self;
} ConfirmClose;

static void
on_close_confirm_choice (GObject *source, GAsyncResult *res, gpointer user_data)
{
  ConfirmClose *cc = user_data;
  SlWindow *self = cc->self;
  g_autoptr (GError) error = NULL;
  int choice = gtk_alert_dialog_choose_finish (GTK_ALERT_DIALOG (source), res, &error);

  if (choice == 1 && self->window) {
    GtkWindow *win = self->window;

    window_teardown_ui (self);
    self->window = NULL;
    gtk_window_destroy (win);
  }
  g_free (cc);
}

static gboolean
on_close_request (GtkWindow *window, gpointer user_data)
{
  SlWindow *self = user_data;
  SlEngineState state = sl_engine_get_state (self->engine);
  gboolean active = state == SL_ENGINE_LIVE || state == SL_ENGINE_TEST ||
                    state == SL_ENGINE_STARTING || self->live_active || self->test_active;

  (void) window;
  if (self->closing)
    return FALSE;

  if (active) {
    GtkAlertDialog *dialog = gtk_alert_dialog_new ("Hentikan siaran dan keluar?");
    const char *buttons[] = {"Batal", "Hentikan dan keluar", NULL};
    ConfirmClose *cc = g_new0 (ConfirmClose, 1);

    gtk_alert_dialog_set_detail (dialog,
                                 "LIVE sedang berjalan. Menutup aplikasi akan memutus siaran.");
    gtk_alert_dialog_set_buttons (dialog, buttons);
    gtk_alert_dialog_set_cancel_button (dialog, 0);
    gtk_alert_dialog_set_default_button (dialog, 0);
    cc->self = self;
    gtk_alert_dialog_choose (dialog, GTK_WINDOW (self->window), NULL, on_close_confirm_choice,
                             cc);
    g_object_unref (dialog);
    return TRUE;
  }

  window_teardown_ui (self);
  return FALSE;
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

static void
window_teardown_ui (SlWindow *self)
{
  if (self->closing)
    return;
  self->closing = TRUE;

  if (self->tick_id) {
    g_source_remove (self->tick_id);
    self->tick_id = 0;
  }
  if (self->autosave_id) {
    g_source_remove (self->autosave_id);
    self->autosave_id = 0;
  }
  if (self->preview_idle_id) {
    g_source_remove (self->preview_idle_id);
    self->preview_idle_id = 0;
  }
  stop_test_timer (self);

  save_config_now (self);
  sl_engine_set_callbacks (self->engine, NULL, NULL, NULL, NULL);
  sl_portal_cancel (self->portal);
  sl_engine_stop (self->engine);
  sl_preview_release_widget (self->preview);
}

void
sl_window_free (SlWindow *self)
{
  if (!self)
    return;

  if (!self->closing)
    window_teardown_ui (self);
  if (self->tick_id)
    g_source_remove (self->tick_id);
  if (self->autosave_id)
    g_source_remove (self->autosave_id);
  if (self->preview_idle_id)
    g_source_remove (self->preview_idle_id);
  stop_test_timer (self);

  sl_engine_set_callbacks (self->engine, NULL, NULL, NULL, NULL);
  sl_engine_set_preview_sink (self->engine, NULL);
  sl_engine_free (self->engine);
  sl_preview_free (self->preview);
  if (self->portal)
    sl_portal_free (self->portal);
  g_clear_object (&self->bus);
  g_clear_pointer (&self->test_path, g_free);
  g_clear_pointer (&self->portal_parent, g_free);
  if (self->webcams)
    g_ptr_array_free (self->webcams, TRUE);
  if (self->webcam_modes)
    g_ptr_array_free (self->webcam_modes, TRUE);
  if (self->desktop_devices)
    g_ptr_array_free (self->desktop_devices, TRUE);
  if (self->mics)
    g_ptr_array_free (self->mics, TRUE);
  if (self->windows)
    g_ptr_array_free (self->windows, TRUE);
  g_strfreev (self->source_ids);
  g_strfreev (self->fps_ids);
  g_strfreev (self->encoder_ids);
  g_free (self->resolution_widths);
  g_free (self->resolution_heights);
  sl_config_free (self->config);
  sl_system_info_free (self->sysinfo);
  g_free (self);
}

gboolean
sl_window_is_streaming (SlWindow *self)
{
  if (!self)
    return FALSE;
  return self->live_active || self->test_active;
}

GtkWindow *
sl_window_get_gtk_window (SlWindow *self)
{
  return self ? self->window : NULL;
}

#ifdef GDK_WINDOWING_WAYLAND
static void
on_toplevel_exported (GdkToplevel *toplevel, const char *handle, gpointer user_data)
{
  SlWindow *self = user_data;
  g_autofree char *stored = g_strdup (handle);

  (void) toplevel;
  g_free (self->portal_parent);
  self->portal_parent = g_strdup_printf ("wayland:%s", stored);
}
#endif

static void
on_window_mapped (GtkWidget *widget, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) widget;
#ifdef GDK_WINDOWING_WAYLAND
  if (sl_session_is_wayland () && !self->portal_parent) {
    GdkSurface *surface = gtk_native_get_surface (GTK_NATIVE (self->window));

    if (surface && GDK_IS_WAYLAND_TOPLEVEL (surface))
      gdk_wayland_toplevel_export_handle (GDK_TOPLEVEL (surface), on_toplevel_exported, self,
                                          NULL);
  }
#endif
  schedule_preview_restart (self);
}

#define SL_COMPACT_WIDTH 900

static void
apply_responsive_layout (SlWindow *self, int width)
{
  gboolean compact = width > 0 && width < SL_COMPACT_WIDTH;

  if (self->layout_applied && self->compact == compact)
    return;
  self->layout_applied = TRUE;
  self->compact = compact;

  if (self->root)
    set_css_class (self->root, "sl-compact", compact);

  if (self->body)
    gtk_orientable_set_orientation (GTK_ORIENTABLE (self->body),
                                    compact ? GTK_ORIENTATION_VERTICAL
                                            : GTK_ORIENTATION_HORIZONTAL);

  if (self->main_col) {
    gtk_widget_set_hexpand (self->main_col, TRUE);
    gtk_widget_set_vexpand (self->main_col, !compact);
  }
  if (self->stage) {
    gtk_widget_set_vexpand (self->stage, !compact);
    gtk_widget_set_size_request (self->stage, -1, compact ? 220 : -1);
  }
  if (self->stage_overlay) {
    gtk_widget_set_size_request (self->stage_overlay, 120, compact ? 160 : 200);
  }
  if (self->side_panel) {
    gtk_widget_set_hexpand (self->side_panel, compact);
    gtk_widget_set_vexpand (self->side_panel, TRUE);
    gtk_widget_set_size_request (self->side_panel, compact ? -1 : 300,
                                 compact ? 200 : -1);
    set_css_class (self->side_panel, "sl-side-compact", compact);
  }
}

static void
on_surface_layout (GdkSurface *surface, int width, int height, gpointer user_data)
{
  (void) surface;
  (void) height;
  apply_responsive_layout (user_data, width);
}

static void
on_window_realize (GtkWidget *widget, gpointer user_data)
{
  GdkSurface *surface = gtk_native_get_surface (GTK_NATIVE (widget));

  if (surface)
    g_signal_connect (surface, "layout", G_CALLBACK (on_surface_layout), user_data);
  apply_responsive_layout (user_data, gtk_widget_get_width (widget));
}

static void
on_window_destroy (GtkWidget *widget, gpointer user_data)
{
  SlWindow *self = user_data;

  (void) widget;
  self->window = NULL;
  window_teardown_ui (self);
}

SlWindow *
sl_window_new (GtkApplication *app, SlSystemInfo *sysinfo)
{
  SlWindow *self = g_new0 (SlWindow, 1);
  GtkWidget *root;
  GtkWidget *body;
  GtkWidget *main_col;
  GtkWidget *window;
  g_autoptr (GError) error = NULL;
  g_autofree char *cfg_path = NULL;

  self->app = app;
  self->sysinfo = sysinfo;
  self->config = sl_config_new();
  self->engine = sl_engine_new ();
  self->preview = sl_preview_new ();

  cfg_path = sl_config_default_path ();
  if (g_file_test (cfg_path, G_FILE_TEST_EXISTS)) {
    if (!sl_config_load (self->config, cfg_path, &error))
      g_warning ("Gagal membaca konfigurasi: %s", error ? error->message : "?");
  }

  if (!sl_preview_attach_sink (self->preview, &error)) {
    g_warning ("Preview tidak tersedia: %s", error ? error->message : "?");
  }
  sl_engine_set_preview_sink (self->engine, sl_preview_get_sink (self->preview));
  sl_engine_set_callbacks (self->engine, engine_state_cb, engine_error_cb, engine_notice_cb,
                           self);

  window = gtk_application_window_new (app);
  self->window = GTK_WINDOW (window);
  gtk_window_set_title (self->window, "Seaavey LIVE");
  gtk_window_set_default_size (self->window, 1180, 720);
  gtk_widget_set_size_request (window, 560, 480);
  gtk_window_set_icon_name (self->window, "id.seaavey.Live");

  self->source_ids = g_strdupv ((gchar *[]){"webcam", "screen", "window", "test", NULL});
  self->fps_ids = g_strdupv ((gchar *[]){"25", "30", "60", NULL});
  self->n_resolutions = 4;
  self->resolution_widths = g_new (gint, 4);
  self->resolution_heights = g_new (gint, 4);
  self->resolution_widths[0] = 720;
  self->resolution_heights[0] = 1280;
  self->resolution_widths[1] = 1080;
  self->resolution_heights[1] = 1920;
  self->resolution_widths[2] = 1280;
  self->resolution_heights[2] = 720;
  self->resolution_widths[3] = 1920;
  self->resolution_heights[3] = 1080;
  {
    guint n = self->sysinfo->encoders->len;

    self->encoder_ids = g_new0 (gchar *, n + 2);
    self->encoder_ids[0] = g_strdup ("auto");
    for (guint i = 0; i < n; i++) {
      const SlEncoderInfo *enc = g_ptr_array_index (self->sysinfo->encoders, i);

      self->encoder_ids[i + 1] = g_strdup (enc->id);
    }
    self->encoder_count = n + 1;
  }

  root = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (root, "sl-root");
  gtk_window_set_child (self->window, root);
  self->root = root;
  gtk_widget_set_size_request (root, -1, -1);

  build_header (self, root);

  body = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_vexpand (body, TRUE);
  gtk_box_append (GTK_BOX (root), body);
  self->body = body;

  main_col = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_hexpand (main_col, TRUE);
  gtk_widget_set_vexpand (main_col, TRUE);
  gtk_box_append (GTK_BOX (main_col), build_stage (self));
  build_stats_bar (self, main_col);
  gtk_box_append (GTK_BOX (body), main_col);
  gtk_box_append (GTK_BOX (body), build_side_panel (self));
  self->main_col = main_col;

  refresh_webcams (self);
  if (!sl_session_is_wayland ())
    refresh_windows (self);
  refresh_audio (self);
  apply_config_to_widgets (self);

  g_signal_connect (self->window, "close-request", G_CALLBACK (on_close_request), self);
  g_signal_connect (self->window, "destroy", G_CALLBACK (on_window_destroy), self);
  g_signal_connect (self->window, "map", G_CALLBACK (on_window_mapped), self);
  g_signal_connect (self->window, "realize", G_CALLBACK (on_window_realize), self);
  apply_responsive_layout (self, 1180);

  return self;
}
