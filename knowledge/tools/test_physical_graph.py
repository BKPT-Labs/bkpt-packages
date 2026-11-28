# SPDX-License-Identifier: LicenseRef-BKPT-Proprietary
import json
import os
import pathlib
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import physical_graph
from author_device_domains import physical_positions


class PhysicalDefinitions(unittest.TestCase):
    pack = pathlib.Path(__file__).resolve().parents[1] / "stm32c5"

    def test_manifest_binds_every_installed_physical_definition_and_its_policy(self):
        inputs = json.loads((self.pack / "knowledge-pack.json").read_bytes())["inputs"]
        for entry in (inputs["physical_chip"], inputs["physical_inventory"], *inputs["physical_boards"].values()):
            self.assertEqual(physical_graph.sha256((self.pack / entry["path"]).read_bytes()), entry["sha256"], entry["path"])

    def test_package_bond_and_pcb_copper_are_independently_identified(self):
        chip = json.loads((self.pack / "graph.json").read_bytes())
        board = json.loads((self.pack / "boards/nucleo-c542rc.physical.json").read_bytes())
        self.assertNotIn("NUCLEO", json.dumps(chip))
        pin = [bond for bond in chip["bonds"] if bond.get("gpio") == "PC3"]
        self.assertEqual([(b["position"], b["pad"]) for b in pin], [("11", "PC3")])
        net = next(net for net in board["nets"] if net["name"] == "PC3")
        self.assertEqual({(c["reference"], c["pin"]) for c in net["contacts"]}, {("U1","11"),("CN7","37")})
        self.assertFalse(any(s["pad"] == "PA5" and s["name"] == "DAC1_OUT2" for s in chip["signals"]))
        self.assertEqual(chip["part_identity"]["source"]["id"], "dfp")
        self.assertEqual(board["device"]["placement"]["source"]["id"], "board-bom")
        self.assertEqual(board["device"]["placement"]["lines"], [181, 181])

    @unittest.skipUnless(os.environ.get("BKPT_KNOWLEDGE_SOURCE_ROOT"), "requires pinned source files")
    def test_generic_generation_and_part_mismatch(self):
        inputs = pathlib.Path(os.environ["BKPT_KNOWLEDGE_SOURCE_ROOT"])
        config = json.loads((self.pack / "imports/physical-chip.json").read_bytes())
        with self.assertRaisesRegex(ValueError, "bind this part"):
            physical_graph.generate(self.pack, {**config, "part":"another-part"}, inputs)
        recipe = json.loads((self.pack / "targets/nucleo-c542rc.json").read_bytes())["physical"]
        target = {"part":"another-part","package":"LQFP64","board":"NUCLEO-C542RC"}
        with self.assertRaisesRegex(ValueError, "firmware target"):
            physical_graph.composition(self.pack, target, inputs, recipe)

    @unittest.skipUnless(os.environ.get("BKPT_KNOWLEDGE_SOURCE_ROOT"), "requires pinned source files")
    def test_wrong_device_reference_cannot_be_joined_to_occupied_copper(self):
        source_root = pathlib.Path(os.environ["BKPT_KNOWLEDGE_SOURCE_ROOT"])
        config = json.loads((self.pack / "imports/physical-board.json").read_bytes())
        with self.assertRaisesRegex(ValueError, "does not place"):
            physical_graph.generate(self.pack, {**config, "device_reference":"U2"}, source_root)

    def test_distinct_pads_may_share_a_position_and_a_supply_may_have_several_pins(self):
        value = {"characteristics":{"package_name":"Q3"},
                 "die_pads":{"GND":{"type":"supply"},"AGND":{"type":"supply"}},
                 "package_pins":["A", "B"], "signals":[],
                 "bonds":[{"position":"A","die_pad":"GND"},{"position":"A","die_pad":"AGND"},
                          {"position":"B","die_pad":"GND"}]}
        def graph():
            data = json.dumps(value,indent=2).encode()
            source = physical_graph.Source({"id":"fixture", "sha256":physical_graph.sha256(data)},data=data)
            return physical_graph.chip_graph({"part":"D", "package":"Q3"}, physical_graph.descriptor.parse(source), {}, [])
        self.assertEqual(len(graph()["bonds"]), 3)
        self.assertEqual(physical_positions(graph()["bonds"], {}), {"A":"GND", "B":"GND"})
        for gpio in ("GND","AGND"):
            with self.assertRaisesRegex(SystemExit, "shared package position A"):
                physical_positions(graph()["bonds"], {gpio})
        value["bonds"].append({"position":"B","die_pad":"GND"})
        with self.assertRaisesRegex(ValueError, "duplicate package bond"):
            graph()

    def test_generator_refuses_empty_nets_and_blank_contacts(self):
        recipe = {"pcb":"board","revision":"A","device_reference":"U1"}
        for contacts, message in (([], "no contacts"), ([{"reference":" ","pin":"1"}], "invalid contact"),
                                  ([{"reference":"U1","pin":" "}], "invalid contact")):
            raw = json.dumps({"pcb":"board","revision":"A","nets":[{"netId":1,"netLabel":"N","net":contacts}]}).encode()
            source = physical_graph.Source({"id":"netlist","sha256":physical_graph.sha256(raw)}, data=raw)
            with self.assertRaisesRegex(ValueError, message):
                physical_graph.board_graph(recipe, physical_graph.descriptor.parse(source), {})

    def test_source_paths_and_manifest_bytes(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            with self.assertRaises(ValueError):
                physical_graph.read_within(root, "../outside")
            copy = root / "pack"
            shutil.copytree(self.pack, copy)
            chip = copy / "graph.json"
            chip.write_bytes(chip.read_bytes() + b" ")
            recipe = json.loads((copy / "targets/nucleo-c542rc.json").read_bytes())["physical"]
            with self.assertRaisesRegex(ValueError, "package manifest"):
                physical_graph.composition(copy, {"board":"NUCLEO-C542RC"}, root, recipe)
