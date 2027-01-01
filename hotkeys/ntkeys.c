// SPDX-License-Identifier: GPL-2.0-only
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define LOAD(lib, name)                                                        \
  __typeof__(&name) p##name = dlsym(lib, #name);                               \
  if (!p##name)                                                                \
  return 2
#define BACKLIGHT "/sys/class/backlight/nt545-backlight/"

static int read_level(const char *path) {
  int v = -1;
  FILE *f = fopen(path, "r");
  if (!f)
    return -1;
  if (fscanf(f, "%d", &v) != 1)
    v = -1;
  fclose(f);
  return v;
}

/* Proportional steps look even to the eye. */
static int next_level(int b, int max, int up) {
  int step = up ? b / 3 : b / 4;
  if (step < 8)
    step = 8;
  b += up ? step : -step;
  return b < 0 ? 0 : b > max ? max : b;
}

/* logind lets the active session set the panel level without root. */
static int set_backlight(int up) {
  int max = read_level(BACKLIGHT "max_brightness");
  int b = read_level(BACKLIGHT "brightness");
  char cmd[400];
  if (max <= 0 || b < 0)
    return 0;
  b = next_level(b, max, up);
  snprintf(cmd, sizeof cmd,
           "busctl call org.freedesktop.login1 "
           "/org/freedesktop/login1/session/auto org.freedesktop.login1.Session "
           "SetBrightness ssu backlight nt545-backlight %d && "
           "notify-send -t 1000 -h "
           "string:x-canonical-private-synchronous:nt545-brightness "
           "-h int:value:%d Brightness '%d%%'",
           b, b * 100 / max, b * 100 / max);
  if (system(cmd))
    fputs("brightness change failed\n", stderr);
  return 1;
}

#ifndef NTKEYS_TEST
int main() {
  void *x = dlopen("libX11.so.6", RTLD_NOW),
       *xi = dlopen("libXi.so.6", RTLD_NOW);
  LOAD(x, XOpenDisplay);
  LOAD(x, XGrabKey);
  LOAD(x, XNextEvent);
  LOAD(x, XInternAtom);
  LOAD(x, XSync);
  LOAD(x, XFree);
  LOAD(xi, XIQueryDevice);
  LOAD(xi, XIFreeDeviceInfo);
  LOAD(xi, XIGetProperty);
  LOAD(xi, XIChangeProperty);
  Display *d = pXOpenDisplay(NULL);
  if (!d)
    return 1;
  if (system("xmodmap -e 'add mod3 = XF86Launch6'"))
    return 3;
  for (int i = 68; i <= 74; i++)
    for (int m = 0; m < 4; m++)
      pXGrabKey(d, i,
                Mod3Mask | ((m & 1) ? LockMask : 0) | ((m & 2) ? Mod2Mask : 0),
                DefaultRootWindow(d), False, GrabModeAsync, GrabModeAsync);
  pXSync(d, False);
  puts("ready");
  fflush(stdout);
  for (;;) {
    XEvent e;
    pXNextEvent(d, &e);
    if (e.type != KeyPress)
      continue;
    int k = e.xkey.keycode - 66;
    printf("Fn F%d\n", k);
    fflush(stdout);
    if (k >= 6 && k <= 8) {
      static Time lastMute;
      if (k == 6 && lastMute && e.xkey.time - lastMute < 450) {
        lastMute = e.xkey.time;
        continue;
      }
      if (k == 6)
        lastMute = e.xkey.time;
      const char *cmd =
          k == 6   ? "wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle"
          : k == 7 ? "wpctl set-volume @DEFAULT_AUDIO_SINK@ 5%-"
                   : "wpctl set-volume @DEFAULT_AUDIO_SINK@ 5%+ -l 1.0";
      if (system(cmd) == 0)
        system("notify-send -t 1000 -h "
               "string:x-canonical-private-synchronous:nt545-volume Audio "
               "\"$(wpctl get-volume @DEFAULT_AUDIO_SINK@)\"");
    } else if ((k == 2 || k == 3) && set_backlight(k == 3)) {
      continue;
    } else if (k == 2 || k == 3) {
      /* No hardware backlight: dim the image only. */
      FILE *f = popen("LC_ALL=C xrandr --verbose | awk '/^eDP-1 "
                      "connected/{a=1} a&&/Brightness:/{print $2;exit}'",
                      "r");
      double b = 1;
      if (!f)
        continue;
      int ok = fscanf(f, "%lf", &b);
      pclose(f);
      if (ok != 1)
        continue;
      b += k == 2 ? -.1 : .1;
      if (b < .3)
        b = .3;
      if (b > 1)
        b = 1;
      char cmd[100];
      snprintf(cmd, sizeof cmd, "xrandr --output eDP-1 --brightness %.2f", b);
      system(cmd);
    } else if (k == 4)
      system("xfce4-display-settings --minimal &");
    else if (k == 5) {
      int n;
      XIDeviceInfo *a = pXIQueryDevice(d, XIAllDevices, &n);
      Atom prop = pXInternAtom(d, "Device Enabled", False);
      for (int i = 0; a && i < n; i++)
        if (strstr(a[i].name, "nt545tp 14E5:650E Touchpad")) {
          Atom t;
          int fmt;
          unsigned long cnt, left;
          unsigned char *v = NULL;
          if (!pXIGetProperty(d, a[i].deviceid, prop, 0, 1, False,
                              AnyPropertyType, &t, &fmt, &cnt, &left, &v) &&
              cnt == 1 && fmt == 8) {
            *v = !*v;
            pXIChangeProperty(d, a[i].deviceid, prop, t, 8, PropModeReplace, v,
                              1);
            pXSync(d, False);
          }
          if (v)
            pXFree(v);
        }
      if (a)
        pXIFreeDeviceInfo(a);
    }
  }
}
#endif
