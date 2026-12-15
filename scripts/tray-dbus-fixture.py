#!/usr/bin/env python3
"""Two-item StatusNotifierItem + DBusMenu fixture for a private session bus."""
import os
import sys

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

DBusGMainLoop(set_as_default=True)
bus = dbus.SessionBus()
fixture_log = open(sys.argv[2], 'w', buffering=1) if len(sys.argv) > 2 else sys.stdout

def note(*parts):
    print(*parts, file=fixture_log, flush=True)

loop = GLib.MainLoop()
registry = dbus.Interface(bus.get_object('org.freedesktop.DBus', '/org/freedesktop/DBus'),
                          'org.freedesktop.DBus')
watcher_interface = 'org.kde.StatusNotifierWatcher'
menu_interface = 'com.canonical.dbusmenu'
root_layout = {
    3: [('Connect to lab Wi-Fi',), ('Disable networking',), ('Airplane mode',)],
    6: [('Output device',), ('Input device',), ('Audio settings',), ('More audio options',)],
    9: [('Open overview',), ('Move window',), ('Display settings',)],
}


def node(item_id, attributes, children=()):
    return dbus.Struct((dbus.Int32(item_id), dbus.Dictionary(attributes, signature='sv'),
                        dbus.Array(children, signature='v')), variant_level=1)


class StatusItem(dbus.service.Object):
    def __init__(self, object_path, suffix):
        super().__init__(bus, object_path)
        self.suffix = suffix

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='s', out_signature='a{sv}')
    def GetAll(self, interface):
        note('SNI GetAll', interface)
        return {'Category': 'ApplicationStatus', 'Id': 'afloat-probe-' + self.suffix,
                'Title': 'Probe tray ' + self.suffix, 'Status': 'Active',
                'IconName': 'application-x-executable',
                'Menu': dbus.ObjectPath('/Menu' + self.suffix), 'ItemIsMenu': dbus.Boolean(True)}

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='ss', out_signature='v')
    def Get(self, interface, name):
        return self.GetAll(interface)[name]


class Menu(dbus.service.Object):
    def __init__(self, object_path, submenus):
        super().__init__(bus, object_path)
        self.object_path = object_path
        self.submenus = submenus
        self.revision = 1

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='s', out_signature='a{sv}')
    def GetAll(self, interface):
        return {'Version': dbus.UInt32(self.revision), 'TextDirection': 'ltr', 'Status': 'normal',
                'IconThemePath': dbus.Array([], signature='s')}

    def node_for(self, item_id, label, children=()):
        text = label[0] if isinstance(label, (tuple, list)) else str(label)
        attrs = {'label': text}
        if children:
            attrs['children-display'] = 'submenu'
        return node(item_id, attrs, children)

    @dbus.service.method(menu_interface, in_signature='iias', out_signature='u(ia{sv}av)')
    def GetLayout(self, parent, depth, properties):
        note('Menu GetLayout', self.object_path, parent, depth)
        children = []
        if parent == 0:
            for item_id, label in ((3, 'Network'), (6, 'Audio'), (9, 'Window manager')):
                nested = [self.node_for(item_id * 100 + index, row)
                          for index, row in enumerate(self.submenus[item_id], 1)]
                children.append(self.node_for(item_id, label, nested))
            children.extend(self.node_for(i, f'Root action {i}') for i in range(10, 23))
        else:
            for item_id, rows in self.submenus.items():
                if item_id * 100 <= parent < (item_id + 1) * 100:
                    children = [self.node_for(parent * 1000 + index, row)
                                for index, row in enumerate(rows, 1)]
                    break
        return dbus.UInt32(self.revision), node(parent, {}, children)

    @dbus.service.method(menu_interface, in_signature='i', out_signature='b')
    def AboutToShow(self, item_id):
        return False

    @dbus.service.method(menu_interface, in_signature='isvu', out_signature='')
    def Event(self, item_id, event_id, data, timestamp):
        note(f'{self.object_path} event {item_id}: {event_id}')

    @dbus.service.signal(menu_interface, signature='ui')
    def LayoutUpdated(self, revision, parent):
        pass

    @dbus.service.method('org.example.AfloatProbe', in_signature='sii', out_signature='')
    def SetSubmenuSize(self, name, item_id, count):
        self.submenus[item_id] = [(f'{name} {index}',) for index in range(1, count + 1)]
        self.revision += 1
        self.LayoutUpdated(dbus.UInt32(self.revision), dbus.Int32(item_id))


class Watcher(dbus.service.Object):
    def __init__(self):
        super().__init__(bus, '/StatusNotifierWatcher')
        self.items = []

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='s', out_signature='a{sv}')
    def GetAll(self, interface):
        note('Watcher GetAll', interface)
        return {'RegisteredStatusNotifierItems': dbus.Array(self.items, signature='s'),
                'IsStatusNotifierHostRegistered': dbus.Boolean(True),
                'ProtocolVersion': dbus.Int32(0)}

    @dbus.service.method('org.freedesktop.DBus.Properties', in_signature='ss', out_signature='v')
    def Get(self, interface, name):
        return self.GetAll(interface)[name]

    @dbus.service.method('org.kde.StatusNotifierWatcher', in_signature='s', out_signature='')
    def RegisterStatusNotifierItem(self, service_or_path):
        note('Watcher register request', service_or_path)
        # The watched item's well-known name is already owned by our connection.
        # Registration therefore publishes that stable name plus its object path.
        if service_or_path not in self.items:
            self.items.append(service_or_path)
            self.StatusNotifierItemRegistered(service_or_path)

    @dbus.service.signal('org.kde.StatusNotifierWatcher', signature='s')
    def StatusNotifierItemRegistered(self, service):
        pass

    @dbus.service.signal('org.kde.StatusNotifierWatcher', signature='s')
    def StatusNotifierItemUnregistered(self, service):
        pass


name = dbus.service.BusName('org.example.AfloatProbe', bus)
watcher_name = dbus.service.BusName(watcher_interface, bus)
watcher = Watcher()
items = [StatusItem('/StatusNotifierItemA', 'A'), StatusItem('/StatusNotifierItemB', 'B')]
item_name_a = dbus.service.BusName('org.example.AfloatProbe.ItemA', bus)
item_name_b = dbus.service.BusName('org.example.AfloatProbe.ItemB', bus)
menus = [Menu('/MenuA', dict(root_layout)), Menu('/MenuB', dict(root_layout))]
menus[1].submenus[6] = [('Audio output 1',), ('Audio output 2',)]
with open(__import__('os').environ['AFLOAT_PROBE_RENDEZVOUS'], 'w') as ready:
    ready.write(bus.get_unique_name())
note('Tray fixture ready')
watcher.RegisterStatusNotifierItem('org.example.AfloatProbe.ItemA/StatusNotifierItemA')
watcher.RegisterStatusNotifierItem('org.example.AfloatProbe.ItemB/StatusNotifierItemB')
loop.run()
