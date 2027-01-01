#include <cairo/cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/memfd.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <systemd/sd-bus.h>

#include "layer-shell.h"

#define MAX_NOTIFS 64
#define MAX_OUTPUTS 16
#define TEXT_SIZE 512
#define BODY_SIZE 2048
#define APP_SIZE 128
#define MARGIN 12
#define WIDTH 360
#define PADDING 12
#define GAP 8

struct output;
struct notif;

struct shm_buffer {
  struct wl_buffer *proxy;
  uint8_t *data;
  size_t size;
  bool busy;
};

struct output {
  struct wl_output *proxy;
  uint32_t globalName;
  char name[64];
  int32_t width;
  int32_t height;
  struct wl_surface *surface;
  struct zwlr_layer_surface_v1 *layerSurface;
  struct wl_callback *frame;
  struct shm_buffer buffers[2];
  bool configured;
  bool dirty;
  struct output *next;
};

struct notif {
  uint32_t id;
  char app[APP_SIZE];
  char summary[TEXT_SIZE];
  char body[BODY_SIZE];
  uint8_t urgency;
  int32_t timeoutMs;
  uint64_t expireMs;
  bool closed;
  bool seen;
};

struct app {
  struct wl_display *display;
  struct wl_registry *registry;
  struct wl_compositor *compositor;
  struct wl_shm *shm;
  struct zwlr_layer_shell_v1 *layerShell;
  struct output *outputs;
  sd_bus *bus;
  sd_bus_slot *slot;
  int busFd;
  int controlFd;
  struct notif notifs[MAX_NOTIFS];
  unsigned notifCount;
  uint32_t nextId;
  bool running;
  bool centerOpen;
  char controlPath[108];
  char statePath[256];
};

static volatile sig_atomic_t stopRequested;
static struct app app;

static uint64_t nowMs(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

static void onSignal(int sig) {
  (void)sig;
  stopRequested = 1;
}

static void copyText(char *dst, size_t dstSize, const char *src) {
  if (!src)
    src = "";
  snprintf(dst, dstSize, "%s", src);
}

static const char *urgencyName(uint8_t urgency) {
  if (urgency == 2)
    return "critical";
  if (urgency == 0)
    return "low";
  return "normal";
}

static void writeState(void) {
  char tmp[300];
  FILE *f;
  unsigned visible = 0;
  unsigned unseen = 0;
  for (unsigned i = 0; i < app.notifCount; ++i) {
    if (app.notifs[i].closed)
      continue;
    visible++;
    if (!app.notifs[i].seen)
      unseen++;
  }
  snprintf(tmp, sizeof(tmp), "%s.tmp", app.statePath);
  f = fopen(tmp, "we");
  if (!f)
    return;
  fprintf(f, "visible=%u\nunseen=%u\ntotal=%u\n", visible, unseen, app.notifCount);
  for (unsigned i = 0; i < app.notifCount; ++i) {
    struct notif *n = &app.notifs[i];
    fprintf(f, "id=%u\napp=%s\nsummary=%s\nbody=%s\nurgency=%s\nclosed=%d\nseen=%d\n---\n",
      n->id, n->app, n->summary, n->body, urgencyName(n->urgency), n->closed ? 1 : 0, n->seen ? 1 : 0);
  }
  fclose(f);
  rename(tmp, app.statePath);
}

static void markDirty(void) {
  for (struct output *o = app.outputs; o; o = o->next) {
    o->dirty = true;
  }
}

static void closeNotif(uint32_t id, const char *reason) {
  for (unsigned i = 0; i < app.notifCount; ++i) {
    if (app.notifs[i].id != id || app.notifs[i].closed)
      continue;
    app.notifs[i].closed = true;
    if (app.bus) {
      sd_bus_emit_signal(app.bus, "/org/freedesktop/Notifications",
        "org.freedesktop.Notifications", "NotificationClosed", "uu", id,
        strcmp(reason, "dismissed") == 0 ? 2u : (strcmp(reason, "expired") == 0 ? 1u : 3u));
    }
    writeState();
    markDirty();
    return;
  }
}

static void expireNotifs(void) {
  uint64_t now = nowMs();
  bool changed = false;
  for (unsigned i = 0; i < app.notifCount; ++i) {
    struct notif *n = &app.notifs[i];
    if (n->closed || n->timeoutMs == 0)
      continue;
    if (n->expireMs <= now) {
      n->closed = true;
      if (app.bus)
        sd_bus_emit_signal(app.bus, "/org/freedesktop/Notifications",
          "org.freedesktop.Notifications", "NotificationClosed", "uu", n->id, 1u);
      changed = true;
    }
  }
  if (changed) {
    writeState();
    markDirty();
  }
}

static struct notif *pushNotif(void) {
  if (app.notifCount < MAX_NOTIFS)
    return &app.notifs[app.notifCount++];
  for (unsigned i = 0; i + 1 < app.notifCount; ++i)
    app.notifs[i] = app.notifs[i + 1];
  return &app.notifs[app.notifCount - 1];
}

static struct notif *findNotif(uint32_t id) {
  for (unsigned i = 0; i < app.notifCount; ++i)
    if (app.notifs[i].id == id)
      return &app.notifs[i];
  return NULL;
}

static void destroyBuffer(struct shm_buffer *buffer) {
  if (buffer->proxy)
    wl_buffer_destroy(buffer->proxy);
  if (buffer->data && buffer->data != MAP_FAILED)
    munmap(buffer->data, buffer->size);
  buffer->proxy = NULL;
  buffer->data = NULL;
  buffer->size = 0;
  buffer->busy = false;
}

static void bufferRelease(void *data, struct wl_buffer *proxy) {
  struct shm_buffer *buffer = data;
  (void)proxy;
  buffer->busy = false;
}

static const struct wl_buffer_listener bufferListener = { .release = bufferRelease };

static bool createBuffer(struct shm_buffer *buffer, int width, int height) {
  int stride = width * 4;
  size_t size = (size_t)stride * (size_t)height;
  int fd = memfd_create("charanotif", MFD_CLOEXEC);
  struct wl_shm_pool *pool;
  if (fd < 0)
    return false;
  if (ftruncate(fd, (off_t)size) < 0) {
    close(fd);
    return false;
  }
  buffer->data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (buffer->data == MAP_FAILED) {
    close(fd);
    buffer->data = NULL;
    return false;
  }
  pool = wl_shm_create_pool(app.shm, fd, (int)size);
  close(fd);
  if (!pool) {
    munmap(buffer->data, size);
    buffer->data = NULL;
    return false;
  }
  buffer->proxy = wl_shm_pool_create_buffer(pool, 0, width, height, stride, WL_SHM_FORMAT_ARGB8888);
  wl_shm_pool_destroy(pool);
  if (!buffer->proxy) {
    munmap(buffer->data, size);
    buffer->data = NULL;
    return false;
  }
  wl_buffer_add_listener(buffer->proxy, &bufferListener, buffer);
  buffer->size = size;
  buffer->busy = false;
  return true;
}

static struct shm_buffer *pickBuffer(struct output *output, int width, int height) {
  for (unsigned i = 0; i < 2; ++i) {
    struct shm_buffer *buffer = &output->buffers[i];
    if (buffer->busy)
      continue;
    if (buffer->proxy && buffer->size == (size_t)width * (size_t)height * 4)
      return buffer;
    destroyBuffer(buffer);
    if (createBuffer(buffer, width, height))
      return buffer;
  }
  return NULL;
}

static void roundRect(cairo_t *cr, double x, double y, double w, double h, double r) {
  double d = r * 2;
  if (d > w) d = w;
  if (d > h) d = h;
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - d / 2, y + d / 2, d / 2, -1.57079632679, 0);
  cairo_arc(cr, x + w - d / 2, y + h - d / 2, d / 2, 0, 1.57079632679);
  cairo_arc(cr, x + d / 2, y + h - d / 2, d / 2, 1.57079632679, 3.14159265359);
  cairo_arc(cr, x + d / 2, y + d / 2, d / 2, 3.14159265359, 4.71238898038);
  cairo_close_path(cr);
}

static int drawNotif(cairo_t *cr, PangoLayout *layout, struct notif *n, int x, int y, int width, bool showState) {
  char title[TEXT_SIZE + APP_SIZE + 24];
  int textWidth = width - PADDING * 2;
  int titleH = 0;
  int bodyH = 0;
  int boxH;
  const char *status = (showState && n->closed) ? " (closed)" : "";
  if (n->app[0])
    snprintf(title, sizeof(title), "%s · %s%s", n->app, n->summary[0] ? n->summary : "Notification", status);
  else
    snprintf(title, sizeof(title), "%s%s", n->summary[0] ? n->summary : "Notification", status);
  pango_layout_set_width(layout, textWidth * PANGO_SCALE);
  pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_text(layout, title, -1);
  pango_layout_get_pixel_size(layout, NULL, &titleH);
  if (n->body[0]) {
    pango_layout_set_text(layout, n->body, -1);
    pango_layout_get_pixel_size(layout, NULL, &bodyH);
  }
  boxH = PADDING + titleH + (bodyH > 0 ? 6 + bodyH : 0) + PADDING;
  cairo_save(cr);
  roundRect(cr, x, y, width, boxH, 10);
  cairo_set_source_rgba(cr, 0.11, 0.13, 0.16, showState && n->closed ? 0.72 : 0.94);
  cairo_fill_preserve(cr);
  if (n->urgency == 2)
    cairo_set_source_rgba(cr, 0.90, 0.45, 0.45, 0.95);
  else
    cairo_set_source_rgba(cr, 0.83, 0.69, 0.52, 0.85);
  cairo_set_line_width(cr, 1.0);
  cairo_stroke(cr);
  cairo_set_source_rgba(cr, 0.93, 0.89, 0.83, 1.0);
  pango_layout_set_text(layout, title, -1);
  cairo_move_to(cr, x + PADDING, y + PADDING);
  pango_cairo_show_layout(cr, layout);
  if (bodyH > 0) {
    cairo_set_source_rgba(cr, 0.80, 0.76, 0.70, 1.0);
    pango_layout_set_text(layout, n->body, -1);
    cairo_move_to(cr, x + PADDING, y + PADDING + titleH + 6);
    pango_cairo_show_layout(cr, layout);
  }
  cairo_restore(cr);
  return boxH;
}

static void renderOutput(struct output *output);
static void frameDone(void *data, struct wl_callback *cb, uint32_t t) {
  struct output *output = data;
  (void)t;
  wl_callback_destroy(cb);
  output->frame = NULL;
  if (output->dirty)
    renderOutput(output);
}
static const struct wl_callback_listener frameListener = { .done = frameDone };

static void layerConfigure(void *data, struct zwlr_layer_surface_v1 *layer, uint32_t serial, uint32_t w, uint32_t h) {
  struct output *output = data;
  (void)w; (void)h;
  zwlr_layer_surface_v1_ack_configure(layer, serial);
  output->configured = true;
  renderOutput(output);
}
static void layerClosed(void *data, struct zwlr_layer_surface_v1 *layer) {
  struct output *output = data;
  (void)layer;
  output->layerSurface = NULL;
  output->configured = false;
}
static const struct zwlr_layer_surface_v1_listener layerListener = {
  .configure = layerConfigure,
  .closed = layerClosed,
};

static void renderOutput(struct output *output) {
  struct shm_buffer *buffer;
  cairo_surface_t *surface;
  cairo_t *cr;
  PangoLayout *layout;
  PangoFontDescription *font;
  int width = WIDTH + MARGIN * 2;
  int height = MARGIN;
  int visibleCount = 0;
  int totalCount = 0;
  if (!output->configured)
    return;
  for (unsigned i = 0; i < app.notifCount; ++i) {
    totalCount++;
    if (!app.notifs[i].closed)
      visibleCount++;
  }
  if (visibleCount == 0 && !app.centerOpen) {
    if (output->layerSurface) {
      zwlr_layer_surface_v1_destroy(output->layerSurface);
      output->layerSurface = NULL;
    }
    if (output->surface) {
      wl_surface_attach(output->surface, NULL, 0, 0);
      wl_surface_commit(output->surface);
    }
    output->dirty = false;
    return;
  }
  if (!output->surface)
    output->surface = wl_compositor_create_surface(app.compositor);
  if (!output->layerSurface) {
    output->layerSurface = zwlr_layer_shell_v1_get_layer_surface(app.layerShell,
      output->surface, output->proxy, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "charanotif");
    zwlr_layer_surface_v1_add_listener(output->layerSurface, &layerListener, output);
    zwlr_layer_surface_v1_set_anchor(output->layerSurface,
      ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_margin(output->layerSurface, MARGIN, MARGIN, MARGIN, MARGIN);
    zwlr_layer_surface_v1_set_keyboard_interactivity(output->layerSurface, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(output->layerSurface, 0);
    wl_surface_commit(output->surface);
    output->configured = false;
    output->dirty = true;
    return;
  }
  {
    cairo_surface_t *measureSurface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, 900);
    cairo_t *mcr = cairo_create(measureSurface);
    layout = pango_cairo_create_layout(mcr);
    font = pango_font_description_from_string("Sarasa Mono J Nerd Font 10");
    pango_layout_set_font_description(layout, font);
    if (app.centerOpen) {
      char header[128];
      int hh = 0;
      snprintf(header, sizeof(header), "Notifications (%d)", totalCount);
      pango_layout_set_width(layout, WIDTH * PANGO_SCALE);
      pango_layout_set_text(layout, header, -1);
      pango_layout_get_pixel_size(layout, NULL, &hh);
      height += PADDING + hh + GAP;
      for (int i = (int)app.notifCount - 1; i >= 0; --i) {
        struct notif *n = &app.notifs[i];
        int h = drawNotif(mcr, layout, n, -10000, -10000, WIDTH, true);
        height += h + GAP;
        n->seen = true;
      }
      if (totalCount == 0)
        height += 40;
    } else {
      for (unsigned i = 0; i < app.notifCount; ++i) {
        struct notif *n = &app.notifs[i];
        int h;
        if (n->closed) continue;
        h = drawNotif(mcr, layout, n, -10000, -10000, WIDTH, false);
        height += h + GAP;
        n->seen = true;
      }
    }
    g_object_unref(layout);
    pango_font_description_free(font);
    cairo_destroy(mcr);
    cairo_surface_destroy(measureSurface);
  }
  if (height < MARGIN + 40)
    height = MARGIN + 40;
  if (height > 900)
    height = 900;
  zwlr_layer_surface_v1_set_size(output->layerSurface, width, height);
  buffer = pickBuffer(output, width, height);
  if (!buffer)
    return;
  memset(buffer->data, 0, buffer->size);
  surface = cairo_image_surface_create_for_data(buffer->data, CAIRO_FORMAT_ARGB32, width, height, width * 4);
  cr = cairo_create(surface);
  layout = pango_cairo_create_layout(cr);
  font = pango_font_description_from_string("Sarasa Mono J Nerd Font 10");
  pango_layout_set_font_description(layout, font);
  {
    int y = MARGIN;
    if (app.centerOpen) {
      char header[128];
      snprintf(header, sizeof(header), "Notifications (%d)", totalCount);
      cairo_save(cr);
      roundRect(cr, MARGIN, y, WIDTH, 34, 10);
      cairo_set_source_rgba(cr, 0.11, 0.13, 0.16, 0.96);
      cairo_fill_preserve(cr);
      cairo_set_source_rgba(cr, 0.83, 0.69, 0.52, 0.85);
      cairo_set_line_width(cr, 1.0);
      cairo_stroke(cr);
      cairo_set_source_rgba(cr, 0.93, 0.89, 0.83, 1.0);
      pango_layout_set_width(layout, WIDTH * PANGO_SCALE);
      pango_layout_set_text(layout, header, -1);
      cairo_move_to(cr, MARGIN + PADDING, y + 8);
      pango_cairo_show_layout(cr, layout);
      cairo_restore(cr);
      y += 34 + GAP;
      if (totalCount == 0) {
        cairo_set_source_rgba(cr, 0.80, 0.76, 0.70, 1.0);
        pango_layout_set_text(layout, "No notifications", -1);
        cairo_move_to(cr, MARGIN + PADDING, y + 4);
        pango_cairo_show_layout(cr, layout);
      } else {
        for (int i = (int)app.notifCount - 1; i >= 0; --i) {
          struct notif *n = &app.notifs[i];
          int h = drawNotif(cr, layout, n, MARGIN, y, WIDTH, true);
          y += h + GAP;
          if (y > height - MARGIN) break;
        }
      }
    } else {
      for (unsigned i = 0; i < app.notifCount; ++i) {
        struct notif *n = &app.notifs[i];
        int h;
        if (n->closed) continue;
        h = drawNotif(cr, layout, n, MARGIN, y, WIDTH, false);
        y += h + GAP;
        if (y > height - MARGIN) break;
      }
    }
  }
  g_object_unref(layout);
  pango_font_description_free(font);
  cairo_destroy(cr);
  cairo_surface_destroy(surface);
  wl_surface_attach(output->surface, buffer->proxy, 0, 0);
  wl_surface_damage_buffer(output->surface, 0, 0, width, height);
  if (output->frame)
    wl_callback_destroy(output->frame);
  output->frame = wl_surface_frame(output->surface);
  wl_callback_add_listener(output->frame, &frameListener, output);
  wl_surface_commit(output->surface);
  buffer->busy = true;
  output->dirty = false;
}


static void outputDone(void *data, struct wl_output *wlOutput) {
  (void)data; (void)wlOutput;
}
static void outputScale(void *data, struct wl_output *wlOutput, int32_t scale) {
  (void)data; (void)wlOutput; (void)scale;
}
static void outputMode(void *data, struct wl_output *wlOutput, uint32_t flags, int32_t w, int32_t h, int32_t refresh) {
  struct output *output = data;
  (void)wlOutput; (void)refresh;
  if (flags & WL_OUTPUT_MODE_CURRENT) {
    output->width = w;
    output->height = h;
  }
}
static void outputGeometry(void *data, struct wl_output *wlOutput, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t subpixel, const char *make, const char *model, int32_t transform) {
  (void)data; (void)wlOutput; (void)x; (void)y; (void)pw; (void)ph; (void)subpixel; (void)make; (void)model; (void)transform;
}
static void outputName(void *data, struct wl_output *wlOutput, const char *name) {
  struct output *output = data;
  (void)wlOutput;
  copyText(output->name, sizeof(output->name), name);
}
static void outputDesc(void *data, struct wl_output *wlOutput, const char *desc) {
  (void)data; (void)wlOutput; (void)desc;
}
static const struct wl_output_listener outputListener = {
  .geometry = outputGeometry,
  .mode = outputMode,
  .done = outputDone,
  .scale = outputScale,
  .name = outputName,
  .description = outputDesc,
};

static void registryGlobal(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
  (void)data;
  if (strcmp(interface, wl_compositor_interface.name) == 0) {
    app.compositor = wl_registry_bind(registry, name, &wl_compositor_interface, version < 4 ? version : 4);
  } else if (strcmp(interface, wl_shm_interface.name) == 0) {
    app.shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
  } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
    app.layerShell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, version < 4 ? version : 4);
  } else if (strcmp(interface, wl_output_interface.name) == 0) {
    struct output *output = calloc(1, sizeof(*output));
    if (!output) return;
    output->globalName = name;
    output->proxy = wl_registry_bind(registry, name, &wl_output_interface, version < 4 ? version : 4);
    wl_output_add_listener(output->proxy, &outputListener, output);
    output->next = app.outputs;
    app.outputs = output;
  }
}
static void registryRemove(void *data, struct wl_registry *registry, uint32_t name) {
  struct output **link = &app.outputs;
  (void)data; (void)registry;
  while (*link) {
    if ((*link)->globalName == name) {
      struct output *o = *link;
      *link = o->next;
      if (o->layerSurface) zwlr_layer_surface_v1_destroy(o->layerSurface);
      if (o->surface) wl_surface_destroy(o->surface);
      destroyBuffer(&o->buffers[0]);
      destroyBuffer(&o->buffers[1]);
      wl_output_destroy(o->proxy);
      free(o);
      return;
    }
    link = &(*link)->next;
  }
}
static const struct wl_registry_listener registryListener = {
  .global = registryGlobal,
  .global_remove = registryRemove,
};

static int parseUrgency(sd_bus_message *msg) {
  int r;
  uint8_t urgency = 1;
  r = sd_bus_message_enter_container(msg, 'a', "{sv}");
  if (r < 0)
    return 1;
  while ((r = sd_bus_message_enter_container(msg, 'e', "sv")) > 0) {
    const char *key = NULL;
    r = sd_bus_message_read(msg, "s", &key);
    if (r < 0) return 1;
    if (key && strcmp(key, "urgency") == 0) {
      r = sd_bus_message_enter_container(msg, 'v', "y");
      if (r >= 0) {
        uint8_t val = 1;
        sd_bus_message_read(msg, "y", &val);
        urgency = val;
        sd_bus_message_exit_container(msg);
      } else {
        sd_bus_message_skip(msg, "v");
      }
    } else {
      sd_bus_message_skip(msg, "v");
    }
    sd_bus_message_exit_container(msg);
  }
  sd_bus_message_exit_container(msg);
  return urgency;
}

static int methodNotify(sd_bus_message *msg, void *userdata, sd_bus_error *retError) {
  const char *appName = "";
  const char *summary = "";
  const char *body = "";
  const char *icon = "";
  uint32_t replacesId = 0;
  int32_t expireTimeout = -1;
  struct notif *n;
  uint8_t urgency = 1;
  int r;
  (void)userdata; (void)retError;
  r = sd_bus_message_read(msg, "susss", &appName, &replacesId, &icon, &summary, &body);
  if (r < 0)
    return r;
  (void)icon;
  r = sd_bus_message_enter_container(msg, 'a', "s");
  if (r < 0) return r;
  while ((r = sd_bus_message_read(msg, "s", NULL)) > 0) {}
  sd_bus_message_exit_container(msg);
  urgency = parseUrgency(msg);
  r = sd_bus_message_read(msg, "i", &expireTimeout);
  if (r < 0) return r;
  if (replacesId != 0)
    n = findNotif(replacesId);
  else
    n = NULL;
  if (!n) {
    n = pushNotif();
    memset(n, 0, sizeof(*n));
    n->id = ++app.nextId;
  }
  copyText(n->app, sizeof(n->app), appName);
  copyText(n->summary, sizeof(n->summary), summary);
  copyText(n->body, sizeof(n->body), body);
  n->urgency = urgency;
  n->closed = false;
  n->seen = false;
  n->timeoutMs = expireTimeout < 0 ? 5000 : expireTimeout;
  if (n->timeoutMs > 0)
    n->expireMs = nowMs() + (uint64_t)n->timeoutMs;
  else
    n->expireMs = 0;
  writeState();
  markDirty();
  return sd_bus_reply_method_return(msg, "u", n->id);
}

static int methodClose(sd_bus_message *msg, void *userdata, sd_bus_error *retError) {
  uint32_t id = 0;
  int r;
  (void)userdata; (void)retError;
  r = sd_bus_message_read(msg, "u", &id);
  if (r < 0) return r;
  closeNotif(id, "closed");
  return sd_bus_reply_method_return(msg, "");
}

static int methodGetCapabilities(sd_bus_message *msg, void *userdata, sd_bus_error *retError) {
  static const char *caps[] = { "body", "persistence", NULL };
  (void)userdata; (void)retError;
  return sd_bus_reply_method_return(msg, "as", 2, caps[0], caps[1]);
}

static int methodGetServerInformation(sd_bus_message *msg, void *userdata, sd_bus_error *retError) {
  (void)userdata; (void)retError;
  return sd_bus_reply_method_return(msg, "ssss", "charanotif", "charawc", "0.1", "1.2");
}

static const sd_bus_vtable notifVtable[] = {
  SD_BUS_VTABLE_START(0),
  SD_BUS_METHOD("Notify", "susssasa{sv}i", "u", methodNotify, SD_BUS_VTABLE_UNPRIVILEGED),
  SD_BUS_METHOD("CloseNotification", "u", "", methodClose, SD_BUS_VTABLE_UNPRIVILEGED),
  SD_BUS_METHOD("GetCapabilities", "", "as", methodGetCapabilities, SD_BUS_VTABLE_UNPRIVILEGED),
  SD_BUS_METHOD("GetServerInformation", "", "ssss", methodGetServerInformation, SD_BUS_VTABLE_UNPRIVILEGED),
  SD_BUS_SIGNAL("NotificationClosed", "uu", 0),
  SD_BUS_SIGNAL("ActionInvoked", "us", 0),
  SD_BUS_VTABLE_END
};

static bool setupBus(void) {
  int r;
  r = sd_bus_open_user(&app.bus);
  if (r < 0) {
    fprintf(stderr, "charanotif: sd_bus_open_user: %s\n", strerror(-r));
    return false;
  }
  r = sd_bus_add_object_vtable(app.bus, &app.slot, "/org/freedesktop/Notifications",
    "org.freedesktop.Notifications", notifVtable, &app);
  if (r < 0) {
    fprintf(stderr, "charanotif: add vtable: %s\n", strerror(-r));
    return false;
  }
  /* Taking the name is the check that this is the only notifier. Another
   * daemon that allows replacement can be displaced; one that does not
   * leaves this instance with nothing to serve, and it must not touch the
   * socket or state file the running one owns. */
  r = sd_bus_request_name(app.bus, "org.freedesktop.Notifications",
    SD_BUS_NAME_REPLACE_EXISTING | SD_BUS_NAME_ALLOW_REPLACEMENT);
  if (r == -EEXIST) {
    fprintf(stderr, "charanotif: another notification daemon already owns "
                    "org.freedesktop.Notifications\n");
    return false;
  }
  if (r < 0) {
    fprintf(stderr, "charanotif: request name: %s\n", strerror(-r));
    return false;
  }
  app.busFd = sd_bus_get_fd(app.bus);
  return true;
}

static const char *socketPath(void) {
  static char path[108];
  const char *runtime = getenv("XDG_RUNTIME_DIR");
  if (runtime && *runtime)
    snprintf(path, sizeof(path), "%s/charanotif.sock", runtime);
  else
    snprintf(path, sizeof(path), "/tmp/charanotif-%d.sock", (int)getuid());
  return path;
}

static const char *statePath(void) {
  static char path[256];
  const char *runtime = getenv("XDG_RUNTIME_DIR");
  if (runtime && *runtime)
    snprintf(path, sizeof(path), "%s/charanotif.state", runtime);
  else
    snprintf(path, sizeof(path), "/tmp/charanotif-%d.state", (int)getuid());
  return path;
}

static void setupControl(void) {
  struct sockaddr_un addr = { .sun_family = AF_UNIX };
  copyText(app.controlPath, sizeof(app.controlPath), socketPath());
  copyText(app.statePath, sizeof(app.statePath), statePath());
  unlink(app.controlPath);
  app.controlFd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (app.controlFd < 0)
    return;
  if (snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", app.controlPath) >= (int)sizeof(addr.sun_path)) {
    close(app.controlFd); app.controlFd = -1; return;
  }
  if (bind(app.controlFd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
    close(app.controlFd); app.controlFd = -1; return;
  }
}

static void handleControl(void) {
  char buf[256];
  ssize_t n;
  for (;;) {
    n = recv(app.controlFd, buf, sizeof(buf) - 1, 0);
    if (n < 0) {
      if (errno == EINTR) continue;
      break;
    }
    buf[n] = '\0';
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = '\0';
    if (strcmp(buf, "dismiss-oldest") == 0) {
      for (unsigned i = 0; i < app.notifCount; ++i) {
        if (!app.notifs[i].closed) { closeNotif(app.notifs[i].id, "dismissed"); break; }
      }
    } else if (strcmp(buf, "dismiss-all") == 0) {
      for (unsigned i = 0; i < app.notifCount; ++i) {
        if (!app.notifs[i].closed) closeNotif(app.notifs[i].id, "dismissed");
      }
    } else if (strncmp(buf, "dismiss ", 8) == 0) {
      closeNotif((uint32_t)strtoul(buf + 8, NULL, 10), "dismissed");
    } else if (strcmp(buf, "toggle-center") == 0) {
      app.centerOpen = !app.centerOpen;
      markDirty();
      writeState();
    } else if (strcmp(buf, "open-center") == 0) {
      app.centerOpen = true;
      markDirty();
      writeState();
    } else if (strcmp(buf, "close-center") == 0) {
      app.centerOpen = false;
      markDirty();
      writeState();
    } else if (strcmp(buf, "list") == 0 || strcmp(buf, "state") == 0) {
      writeState();
    }
  }
}

static int nextTimeoutMs(void) {
  uint64_t now = nowMs();
  uint64_t next = UINT64_MAX;
  for (unsigned i = 0; i < app.notifCount; ++i) {
    struct notif *n = &app.notifs[i];
    if (n->closed || n->timeoutMs == 0) continue;
    if (n->expireMs < next) next = n->expireMs;
  }
  if (next == UINT64_MAX) return -1;
  if (next <= now) return 0;
  if (next - now > INT32_MAX) return INT32_MAX;
  return (int)(next - now);
}

static void flushDirty(void) {
  expireNotifs();
  for (struct output *o = app.outputs; o; o = o->next) {
    if (o->dirty && o->configured)
      renderOutput(o);
  }
}

static void cleanup(void) {
  struct output *o = app.outputs;
  while (o) {
    struct output *next = o->next;
    if (o->layerSurface) zwlr_layer_surface_v1_destroy(o->layerSurface);
    if (o->frame) wl_callback_destroy(o->frame);
    if (o->surface) wl_surface_destroy(o->surface);
    destroyBuffer(&o->buffers[0]);
    destroyBuffer(&o->buffers[1]);
    if (o->proxy) wl_output_destroy(o->proxy);
    free(o);
    o = next;
  }
  if (app.controlFd >= 0) close(app.controlFd);
  if (app.controlPath[0]) unlink(app.controlPath);
  if (app.statePath[0]) unlink(app.statePath);
  if (app.slot) sd_bus_slot_unref(app.slot);
  if (app.bus) { sd_bus_flush_close_unref(app.bus); app.bus = NULL; }
  if (app.layerShell) zwlr_layer_shell_v1_destroy(app.layerShell);
  if (app.shm) wl_shm_destroy(app.shm);
  if (app.compositor) wl_compositor_destroy(app.compositor);
  if (app.registry) wl_registry_destroy(app.registry);
  if (app.display) wl_display_disconnect(app.display);
}

int main(void) {
  struct pollfd pfds[3];
  nfds_t nfds = 0;
  signal(SIGINT, onSignal);
  signal(SIGTERM, onSignal);
  app.controlFd = -1;
  app.busFd = -1;
  app.display = wl_display_connect(NULL);
  if (!app.display) {
    fprintf(stderr, "charanotif: cannot connect to Wayland display\n");
    return 1;
  }
  app.registry = wl_display_get_registry(app.display);
  wl_registry_add_listener(app.registry, &registryListener, &app);
  if (wl_display_roundtrip(app.display) < 0 || wl_display_roundtrip(app.display) < 0) {
    fprintf(stderr, "charanotif: Wayland roundtrip failed\n");
    cleanup();
    return 1;
  }
  if (!app.compositor || !app.shm || !app.layerShell) {
    fprintf(stderr, "charanotif: missing required Wayland globals\n");
    cleanup();
    return 1;
  }
  /* The bus name comes first: if another notifier owns it, this process
   * has no business replacing that instance's control socket or state. */
  if (!setupBus()) {
    cleanup();
    return 1;
  }
  setupControl();
  writeState();
  app.running = true;
  while (app.running && !stopRequested) {
    int timeout;
    nfds = 0;
    pfds[nfds++] = (struct pollfd){ wl_display_get_fd(app.display), POLLIN, 0 };
    if (app.busFd >= 0)
      pfds[nfds++] = (struct pollfd){ app.busFd, POLLIN, 0 };
    if (app.controlFd >= 0)
      pfds[nfds++] = (struct pollfd){ app.controlFd, POLLIN, 0 };
    if (wl_display_flush(app.display) < 0 && errno == EAGAIN)
      pfds[0].events |= POLLOUT;
    timeout = nextTimeoutMs();
    if (poll(pfds, nfds, timeout) < 0 && errno != EINTR)
      break;
    if (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL))
      break;
    if (pfds[0].revents & POLLIN) {
      if (wl_display_dispatch(app.display) < 0)
        break;
    }
    if (app.bus) {
      while (sd_bus_process(app.bus, NULL) > 0) {}
    }
    if (app.controlFd >= 0 && nfds >= 3 && (pfds[nfds - 1].revents & POLLIN))
      handleControl();
    else if (app.controlFd >= 0) {
      /* control fd position depends on bus fd presence */
      for (nfds_t i = 1; i < nfds; ++i)
        if (pfds[i].fd == app.controlFd && (pfds[i].revents & POLLIN))
          handleControl();
    }
    flushDirty();
  }
  cleanup();
  return 0;
}
