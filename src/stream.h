#pragma once

#include <gio/gio.h>
#include <glib.h>
#include <gst/gst.h>

#include "config.h"
#include "system_info.h"

typedef enum {
  SL_ENGINE_IDLE = 0,
  SL_ENGINE_STARTING,
  SL_ENGINE_PREVIEW,
  SL_ENGINE_LIVE,
  SL_ENGINE_TEST,
  SL_ENGINE_STOPPING,
} SlEngineState;

typedef enum {
  SL_ENGINE_MODE_PREVIEW = 0,
  SL_ENGINE_MODE_LIVE,
  SL_ENGINE_MODE_TEST,
} SlEngineMode;

typedef struct {
  SlEngineMode mode;
  SlSourceType source;
  char *window_xid;
  char *webcam_device;
  int webcam_width;
  int webcam_height;
  int webcam_fps;
  gboolean webcam_mjpeg;
  char *mic_device;
  double mic_volume;
  gboolean mic_mute;
  char *desktop_device;
  double desktop_volume;
  gboolean desktop_mute;
  int width;
  int height;
  int fps;
  int bitrate_kbps;
  gboolean fit_crop;
  char *rtmp_url;   /* already includes the stream key */
  char *encoder_id; /* preferred encoder, NULL = auto */
  char *parent_window;
  char *test_output; /* file path for SL_ENGINE_MODE_TEST */
  int portal_fd;      /* >= 0 when the video source is the portal PipeWire stream */
  guint32 portal_node;
  guint64 portal_serial;
} SlEngineRequest;

typedef struct {
  guint fps;            /* encoded fps since previous sample */
  guint64 frames_in;    /* cumulative captured frames */
  guint64 frames_out;   /* cumulative encoded frames */
  guint64 dropped;      /* cumulative captured frames that never got encoded */
  guint64 bytes_out;    /* cumulative muxed bytes */
  guint kbps;           /* averaged since previous sample */
  double mic_db;
  double desktop_db;
  double master_db;
  gint64 duration_ms;
  char encoder_label[64];
  char encoder_element[32];
  gboolean hardware;
  gboolean fallback_used;
} SlEngineStats;

typedef struct _SlEngine SlEngine;

typedef void (*SlEngineStateFunc) (SlEngine *engine, SlEngineState state, gpointer user_data);
typedef void (*SlEngineErrorFunc) (SlEngine *engine, const char *message, gpointer user_data);
typedef void (*SlEngineNoticeFunc) (SlEngine *engine, const char *message, gpointer user_data);

void sl_engine_request_init (SlEngineRequest *req);
void sl_engine_request_clear (SlEngineRequest *req);
void sl_engine_request_from_config (SlEngineRequest *req, const SlConfig *cfg, SlEngineMode mode,
                                    const char *stream_key, const char *encoder_id);

SlEngine *sl_engine_new (void);
void sl_engine_free (SlEngine *engine);

void sl_engine_set_callbacks (SlEngine *engine, SlEngineStateFunc state_func,
                              SlEngineErrorFunc error_func, SlEngineNoticeFunc notice_func,
                              gpointer user_data);
/* Engine keeps its own reference; pass NULL to detach. */
void sl_engine_set_preview_sink (SlEngine *engine, GstElement *sink);

gboolean sl_engine_start (SlEngine *engine, const SlEngineRequest *req, GError **error);
void sl_engine_stop (SlEngine *engine);

SlEngineState sl_engine_get_state (SlEngine *engine);
SlEngineMode sl_engine_get_mode (SlEngine *engine);

void sl_engine_update_audio (SlEngine *engine, gboolean mic, double volume, gboolean mute);
void sl_engine_set_preview_active (SlEngine *engine, gboolean active);
void sl_engine_sample_stats (SlEngine *engine, SlEngineStats *stats);

/* Helpers shared with the UI. */
char *sl_engine_default_test_path (void);
