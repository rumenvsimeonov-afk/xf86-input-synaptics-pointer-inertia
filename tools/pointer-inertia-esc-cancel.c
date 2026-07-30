/*
 * Listen for Escape and request pointer-inertia drag-lock cancellation.
 * Left Shift + Escape requests a one-shot pointer-inertia state dump instead.
 *
 * This helper intentionally runs outside the input driver. X.Org input
 * drivers do not receive each other's event streams, so keyboard-triggered
 * touchpad cancellation is cleaner as a small X session process.
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <X11/Xatom.h>
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/extensions/XInput2.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "synaptics-properties.h"

static const char *device_name;
static int verbose;
static int left_shift_down;

static void
copy_recent_snapshot_lines(FILE *out, const char *path)
{
    char lines[80][2048];
    char buffer[2048];
    int count = 0;
    FILE *in;

    in = fopen(path, "r");
    if (!in) {
        fprintf(out, "Cannot read %s\n", path);
        return;
    }

    while (fgets(buffer, sizeof(buffer), in)) {
        if (!strstr(buffer, "Pointer inertia snapshot"))
            continue;

        snprintf(lines[count % 80], sizeof(lines[0]), "%s", buffer);
        count++;
    }

    fclose(in);

    if (count == 0) {
        fprintf(out, "No Pointer inertia snapshot lines found in %s\n", path);
        return;
    }

    for (int i = count > 80 ? count - 80 : 0; i < count; i++)
        fputs(lines[i % 80], out);
}

static void
write_snapshot_file(int deviceid)
{
    const char *home;
    char dir[1024];
    char path[1200];
    char stamp[64];
    time_t now;
    struct tm local;
    FILE *out;

    usleep(200000);

    home = getenv("HOME");
    if (!home || !home[0])
        home = "/tmp";

    snprintf(dir, sizeof(dir), "%s/input-diagnostics", home);
    mkdir(dir, 0755);

    now = time(NULL);
    localtime_r(&now, &local);
    strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &local);
    snprintf(path, sizeof(path), "%s/pointer-inertia-state-%s.log", dir,
             stamp);

    out = fopen(path, "w");
    if (!out) {
        if (verbose)
            fprintf(stderr, "Could not write %s\n", path);
        return;
    }

    fprintf(out, "wall=");
    strftime(stamp, sizeof(stamp), "%F %T %z", &local);
    fprintf(out, "%s\n", stamp);
    fprintf(out, "deviceid=%d\n\n", deviceid);

    copy_recent_snapshot_lines(out, "/var/log/Xorg.0.log");
    fclose(out);

    if (verbose)
        fprintf(stderr, "Pointer inertia state file: %s\n", path);
}

static void
usage(int status)
{
    fprintf(stderr,
            "Usage: pointer-inertia-esc-cancel [-n device-name] [-v]\n"
            "  -n  Use the named touchpad instead of auto-detecting one\n"
            "  -v  Print a line each time Escape requests cancellation or dump\n");
    exit(status);
}

static int
device_has_property(Display *display, int deviceid, Atom property)
{
    Atom type;
    int format;
    unsigned long nitems;
    unsigned long bytes_after;
    unsigned char *data = NULL;
    int rc;

    rc = XIGetProperty(display, deviceid, property, 0, 1, False,
                       AnyPropertyType, &type, &format, &nitems,
                       &bytes_after, &data);
    if (data)
        XFree(data);

    return rc == Success && type != None;
}

static int
find_touchpad(Display *display, Atom cancel_property)
{
    XIDeviceInfo *devices;
    int ndevices;
    int deviceid = -1;

    devices = XIQueryDevice(display, XIAllDevices, &ndevices);
    if (!devices)
        return -1;

    for (int i = 0; i < ndevices; i++) {
        if (device_name && strcmp(devices[i].name, device_name) != 0)
            continue;
        if (!device_has_property(display, devices[i].deviceid,
                                 cancel_property))
            continue;

        deviceid = devices[i].deviceid;
        if (verbose)
            fprintf(stderr, "Using touchpad: %s (id %d)\n",
                    devices[i].name, deviceid);
        break;
    }

    XIFreeDeviceInfo(devices);
    return deviceid;
}

static void
trigger_property(Display *display, int deviceid, Atom property,
                 const char *description)
{
    unsigned char value;

    value = 0;
    XIChangeProperty(display, deviceid, property, XA_INTEGER, 8,
                     PropModeReplace, &value, 1);
    value = 1;
    XIChangeProperty(display, deviceid, property, XA_INTEGER, 8,
                     PropModeReplace, &value, 1);
    value = 0;
    XIChangeProperty(display, deviceid, property, XA_INTEGER, 8,
                     PropModeReplace, &value, 1);
    XFlush(display);

    if (verbose)
        fprintf(stderr, "%s\n", description);
}

static void
select_raw_keyboard_events(Display *display)
{
    unsigned char mask[XIMaskLen(XI_RawKeyRelease)] = { 0 };
    XIEventMask event_mask;
    int major = 2;
    int minor = 0;

    if (XIQueryVersion(display, &major, &minor) != Success) {
        fprintf(stderr, "XInput2 is not available.\n");
        exit(1);
    }

    XISetMask(mask, XI_RawKeyPress);
    XISetMask(mask, XI_RawKeyRelease);
    event_mask.deviceid = XIAllMasterDevices;
    event_mask.mask_len = sizeof(mask);
    event_mask.mask = mask;

    XISelectEvents(display, DefaultRootWindow(display), &event_mask, 1);
    XFlush(display);
}

int
main(int argc, char **argv)
{
    Display *display;
    Atom cancel_property;
    Atom dump_property;
    int xi_opcode;
    int xi_event;
    int xi_error;
    int deviceid;
    int opt;

    while ((opt = getopt(argc, argv, "hn:v")) != -1) {
        switch (opt) {
        case 'n':
            device_name = optarg;
            break;
        case 'v':
            verbose = 1;
            break;
        case 'h':
            usage(0);
            break;
        default:
            usage(2);
            break;
        }
    }

    display = XOpenDisplay(NULL);
    if (!display) {
        fprintf(stderr, "Cannot open X display.\n");
        return 1;
    }

    if (!XQueryExtension(display, "XInputExtension", &xi_opcode, &xi_event,
                         &xi_error)) {
        fprintf(stderr, "XInput extension is not available.\n");
        return 1;
    }

    cancel_property =
        XInternAtom(display, SYNAPTICS_PROP_POINTER_INERTIA_DRAG_LOCK_CANCEL,
                    True);
    if (cancel_property == None) {
        fprintf(stderr, "Pointer inertia drag-lock cancel property is absent.\n");
        return 1;
    }

    dump_property =
        XInternAtom(display, SYNAPTICS_PROP_POINTER_INERTIA_STATE_DUMP, True);
    if (dump_property == None) {
        fprintf(stderr, "Pointer inertia state dump property is absent.\n");
        return 1;
    }

    deviceid = find_touchpad(display, cancel_property);
    if (deviceid < 0) {
        fprintf(stderr, "No touchpad with pointer inertia cancel property found.\n");
        return 1;
    }

    select_raw_keyboard_events(display);

    for (;;) {
        XEvent event;

        XNextEvent(display, &event);
        if (event.xcookie.type != GenericEvent ||
            event.xcookie.extension != xi_opcode)
            continue;

        if (!XGetEventData(display, &event.xcookie))
            continue;

        if (event.xcookie.evtype == XI_RawKeyPress ||
            event.xcookie.evtype == XI_RawKeyRelease) {
            XIRawEvent *raw = event.xcookie.data;
            KeySym keysym = XkbKeycodeToKeysym(display, raw->detail, 0, 0);

            if (keysym == XK_Shift_L) {
                left_shift_down = event.xcookie.evtype == XI_RawKeyPress;
            }
            else if (event.xcookie.evtype == XI_RawKeyPress &&
                     keysym == XK_Escape) {
                if (left_shift_down)
                    trigger_property(display, deviceid, dump_property,
                                     "Left Shift+Escape requested pointer inertia state dump");
                else
                    trigger_property(display, deviceid, cancel_property,
                                     "Escape requested drag-lock cancellation");

                if (left_shift_down)
                    write_snapshot_file(deviceid);
            }
        }

        XFreeEventData(display, &event.xcookie);
    }

    return 0;
}
