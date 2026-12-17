# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import tempfile
import unittest
from boot import attach


class Monitor:
    def __init__(self, path):
        self.path = path
        self.name = attach.NAME
        self.nodes = {}
        self.blocks = [{"device":"base", "inserted":{"ro":False}},
                       {"device":"esp", "inserted":{"ro":True}},
                       {"device":"target","inserted":{"ro":False,"drv":"raw",
                            "file":str(path/"tahoe-vm/target.raw")}}]
        self.commands = []
        self.fail = None

    def run(self, method, **args):
        self.commands.append(method)
        if method == self.fail:
            raise RuntimeError("injected failure")
        if method == "query-name":
            return {"name":self.name}
        if method == "query-status":
            return {"running":True}
        if method == "query-block":
            return self.blocks
        if method == "query-named-block-nodes":
            return list(self.nodes.values())
        if method == "blockdev-add":
            assert args["read-only"]
            name = args["node-name"]
            self.nodes[name] = {"node-name":name,"ro":True,"drv":args["driver"],
                                "file":str(self.path/"installer.iso")}
        elif method == "blockdev-del":
            del self.nodes[args["node-name"]]
        elif method == "device_add":
            assert args["bus"] == "xhci.0" and args["driver"] == "usb-storage"
            self.blocks.append({"qdev":args["id"],"inserted":self.nodes[args["drive"]]})
        else:
            raise AssertionError(method)


class Attachment(unittest.TestCase):
    def setUp(self):
        holder = tempfile.TemporaryDirectory()
        self.addCleanup(holder.cleanup)
        self.lab = Path(holder.name)
        self.q = Monitor(self.lab)
        self.image = self.lab/"installer.iso"
        self.image.write_bytes(b"unit-test")

    def test_repeat_is_read_only(self):
        attach.verify_guest(self.q,self.lab)
        self.assertTrue(attach.attach(self.q,self.image))
        self.assertFalse(attach.attach(self.q,self.image))
        self.assertEqual(self.q.commands.count("device_add"),1)
        self.q.nodes[attach.NODES[1]]["ro"] = False
        with self.assertRaises(ValueError):
            attach.attach(self.q,self.image)

    def test_wrong_vm_or_target(self):
        self.q.name = "unrelated machine"
        with self.assertRaises(ValueError):
            attach.verify_guest(self.q,self.lab)
        self.q.name = attach.NAME
        self.q.blocks[2]["inserted"]["file"] = "other.raw"
        with self.assertRaises(ValueError):
            attach.verify_guest(self.q,self.lab)
        self.assertNotIn("device_add",self.q.commands)

    def test_usb_port_busy(self):
        self.q.fail = "device_add"
        with self.assertRaises(RuntimeError):
            attach.attach(self.q,self.image)
        self.assertFalse(self.q.nodes)
        self.assertNotIn("device_del",self.q.commands)
        self.assertEqual(len(self.q.blocks),3)


if __name__ == "__main__":
    unittest.main()
