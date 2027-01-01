import Gio from 'gi://Gio';
import Meta from 'gi://Meta';
import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';

const BUS_NAME = 'dev.vibepollo.GnomeFocus';
const OBJECT_PATH = '/dev/vibepollo/GnomeFocus';
const MAX_PIDS = 256;
const MAX_IDENTITIES = 256;

const DBUS_IFACE_XML = `
<node>
  <interface name="dev.vibepollo.GnomeFocus">
    <method name="Query">
      <arg type="au" direction="in" name="pids"/>
      <arg type="s" direction="out" name="result"/>
    </method>
    <method name="Activate">
      <arg type="au" direction="in" name="pids"/>
      <arg type="as" direction="in" name="identities"/>
      <arg type="s" direction="out" name="result"/>
    </method>
  </interface>
</node>
`;

function collectWindows(pids, activateSet) {
    const pidSet = new Set();
    if (Array.isArray(pids)) {
        const limit = Math.min(pids.length, MAX_PIDS);
        for (let i = 0; i < limit; i++) {
            const pid = Number(pids[i]);
            if (Number.isInteger(pid) && pid > 0)
                pidSet.add(pid);
        }
    }

    const active = global.display.get_focus_window();
    let foregroundPid = 0;
    if (active &&
        active.get_window_type() === Meta.WindowType.NORMAL &&
        !active.minimized) {
        const pid = Number(active.get_pid());
        if (Number.isInteger(pid) && pid > 0)
            foregroundPid = pid;
    }

    const actors = global.get_window_actors();
    const windows = [];
    for (let i = 0; i < actors.length; i++) {
        const win = actors[i]?.get_meta_window?.();
        if (!win)
            continue;
        if (win.get_window_type() !== Meta.WindowType.NORMAL || win.is_skip_taskbar())
            continue;
        const pid = Number(win.get_pid());
        if (!Number.isInteger(pid) || pid <= 0 || !pidSet.has(pid))
            continue;
        const id = win.get_id();
        if (id === undefined || id === null)
            continue;
        windows.push({
            win,
            identity: `${pid}:${id}`,
            fullscreen: Boolean(win.is_fullscreen()),
        });
    }

    // Prefer a fullscreen game over its launcher/dialog, without matching titles.
    windows.sort((a, b) => Number(b.fullscreen) - Number(a.fullscreen));

    const result = {
        foreground_pid: foregroundPid,
        windows: [],
        focused: false,
    };

    for (let i = 0; i < windows.length; i++) {
        const entry = windows[i];
        result.windows.push(entry.identity);
        if (!activateSet || result.focused || !activateSet.has(entry.identity))
            continue;
        if (entry.win.minimized)
            entry.win.unminimize();
        entry.win.activate(global.get_current_time());
        result.focused = global.display.get_focus_window() === entry.win ||
            Boolean(entry.win.has_focus?.());
        if (result.focused)
            result.foreground_pid = Number(entry.win.get_pid()) || result.foreground_pid;
    }

    return JSON.stringify(result);
}

export default class VibepolloFocusExtension extends Extension {
    enable() {
        this._dbusImpl = Gio.DBusExportedObject.wrapJSObject(DBUS_IFACE_XML, {
            Query(pids) {
                return collectWindows(pids, null);
            },
            Activate(pids, identities) {
                const activateSet = new Set();
                if (Array.isArray(identities)) {
                    const limit = Math.min(identities.length, MAX_IDENTITIES);
                    for (let i = 0; i < limit; i++) {
                        if (typeof identities[i] === 'string' && identities[i].length > 0)
                            activateSet.add(identities[i]);
                    }
                }
                return collectWindows(pids, activateSet.size > 0 ? activateSet : null);
            },
        });
        this._dbusImpl.export(Gio.DBus.session, OBJECT_PATH);
        this._nameId = Gio.bus_own_name(
            Gio.BusType.SESSION,
            BUS_NAME,
            Gio.BusNameOwnerFlags.NONE,
            null,
            null,
            null
        );
    }

    disable() {
        if (this._nameId) {
            Gio.bus_unown_name(this._nameId);
            this._nameId = 0;
        }
        if (this._dbusImpl) {
            this._dbusImpl.unexport();
            this._dbusImpl = null;
        }
    }
}
