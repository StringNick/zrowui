#!/usr/bin/python3
"""A Secret Service that plays the person: what a real one shows on the screen, this one answers by itself. For secrets_check.sh, on a bus of its own.

  secret_service.py HOW LOG

HOW: yes      the collection is locked, the person opens it
     no       the person refuses
     dies     the service ends while it asks
     silent   nobody answers, until the caller dismisses the question
     new-yes  there is no collection, the person makes one
     new-no   there is none, and the person does not want one
     second   the entry "kept" of the check lies in a second collection

LOG gets a line for every question, every dismissal, and how many entries each collection holds after a change.
"""
import os
import sys

import dbus
import dbus.mainloop.glib
import dbus.service
from gi.repository import GLib

HOW, LOG = sys.argv[1], sys.argv[2]
SECRET = "org.freedesktop.Secret."
ROOT = "/org/freedesktop/secrets"
PROPS = "org.freedesktop.DBus.Properties"
KEPT = {"xdg:schema": "org.freedesktop.Secret.Generic", "service": "zrowui-secrets-check", "account": "kept"}
collections, count = {}, 0


def log(line: str) -> None:
    with open(LOG, "a") as f:
        f.write(line + "\n")


def counts() -> None:
    log("entries: " + " ".join(f"{c.name}={len(c.entries)}" for c in collections.values()))


def path(p: str) -> dbus.ObjectPath:
    return dbus.ObjectPath(p)


class Locked(dbus.DBusException):
    _dbus_error_name = SECRET + "Error.IsLocked"


class Entry(dbus.service.Object):
    def __init__(self, at, where, attributes, value):
        super().__init__(BUS, at)
        self.at, self.where, self.attributes, self.value = at, where, attributes, value

    @dbus.service.method(SECRET + "Item", in_signature="o", out_signature="(oayays)")
    def GetSecret(self, session):
        if self.where.locked:
            raise Locked()
        return (session, dbus.ByteArray(b""), dbus.ByteArray(self.value), "application/octet-stream")

    @dbus.service.method(SECRET + "Item", in_signature="(oayays)", byte_arrays=True)
    def SetSecret(self, secret):
        if self.where.locked:
            raise Locked()
        self.value = bytes(secret[2])
        counts()

    @dbus.service.method(SECRET + "Item", out_signature="o")
    def Delete(self):
        self.where.entries.remove(self)
        self.remove_from_connection()
        counts()
        return path("/")

    @dbus.service.method(PROPS, in_signature="ssv")
    def Set(self, iface, name, value):
        pass


class Collection(dbus.service.Object):
    def __init__(self, name, locked):
        super().__init__(BUS, f"{ROOT}/collection/{name}")
        self.name, self.locked, self.entries = name, locked, []
        collections[name] = self

    @dbus.service.method(SECRET + "Collection", in_signature="a{sv}(oayays)b", out_signature="oo", byte_arrays=True)
    def CreateItem(self, properties, secret, replace):
        global count
        if self.locked:
            raise Locked()
        count += 1
        e = Entry(f"{ROOT}/collection/{self.name}/{count}", self, dict(properties[SECRET + "Item.Attributes"]), bytes(secret[2]))
        self.entries.append(e)
        counts()
        return path(e.at), path("/")

    @dbus.service.method(PROPS, in_signature="ss", out_signature="v")
    def Get(self, iface, name):
        return dbus.Boolean(self.locked)


class Prompt(dbus.service.Object):
    def __init__(self, does):
        global count
        count += 1
        self.at, self.does = f"{ROOT}/prompt/p{count}", does
        super().__init__(BUS, self.at)

    @dbus.service.signal(SECRET + "Prompt", signature="bv")
    def Completed(self, dismissed, result):
        pass

    @dbus.service.method(SECRET + "Prompt", in_signature="s")
    def Prompt(self, window):
        log("asked")
        if HOW == "dies":
            GLib.timeout_add(100, lambda: os._exit(0))
        elif HOW.endswith("yes"):
            GLib.timeout_add(100, lambda: self.Completed(False, self.does()) or False)
        elif HOW.endswith("no"):
            GLib.timeout_add(100, lambda: self.Completed(True, dbus.Array([], signature="o")) or False)

    @dbus.service.method(SECRET + "Prompt")
    def Dismiss(self):
        log("dismissed")
        self.Completed(True, dbus.Array([], signature="o"))


class Service(dbus.service.Object):
    @dbus.service.method(SECRET + "Service", in_signature="sv", out_signature="vo")
    def OpenSession(self, algorithm, given):
        return dbus.String("", variant_level=1), path(ROOT + "/session/s")

    @dbus.service.method(SECRET + "Service", in_signature="a{ss}", out_signature="aoao")
    def SearchItems(self, attributes):
        open_, locked = dbus.Array([], signature="o"), dbus.Array([], signature="o")
        for c in collections.values():
            for e in c.entries:
                if all(e.attributes.get(k) == v for k, v in attributes.items()):
                    (locked if c.locked else open_).append(path(e.at))
        return open_, locked

    @dbus.service.method(SECRET + "Service", in_signature="ao", out_signature="aoo")
    def Unlock(self, objects):
        def does():
            for c in collections.values():
                c.locked = False
            return dbus.Array([path(o) for o in objects], signature="o", variant_level=1)

        return dbus.Array([], signature="o"), path(Prompt(does).at)

    @dbus.service.method(SECRET + "Service", in_signature="s", out_signature="o")
    def ReadAlias(self, name):
        return path(f"{ROOT}/collection/first" if "first" in collections else "/")

    @dbus.service.method(SECRET + "Service", in_signature="a{sv}s", out_signature="oo")
    def CreateCollection(self, properties, alias):
        def does():
            Collection("first", False)
            return dbus.ObjectPath(f"{ROOT}/collection/first", variant_level=1)

        return path("/"), path(Prompt(does).at)


dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
BUS = dbus.SessionBus()
name = dbus.service.BusName("org.freedesktop.secrets", BUS)
service = Service(BUS, ROOT)
if not HOW.startswith("new"):
    Collection("first", HOW != "second")
if HOW == "second":
    second = Collection("second", False)
    second.entries.append(Entry(f"{ROOT}/collection/second/0", second, KEPT, b"older"))
log("ready")
GLib.MainLoop().run()
