# SPDX-License-Identifier: LicenseRef-BKPT-Proprietary
"""Author package bonding and PCB copper from the pinned manufacturer design files."""
import argparse
import json
from pathlib import Path
import xml.etree.ElementTree as ET

import descriptor
from author_device_inventory import Source, sha256


def read_within(root, name):
    path = Path(name)
    if path.is_absolute() or path.drive or ".." in path.parts:
        raise ValueError(f"expected a relative file inside {root}: {name}")
    resolved = (root / path).resolve(strict=True)
    if not resolved.is_relative_to(root.resolve()) or not resolved.is_file():
        raise ValueError(f"file outside root or not regular: {name}")
    return resolved.read_bytes()


def one_source(records, source_id):
    records = [row for row in records if row["id"] == source_id]
    if len(records) != 1:
        raise ValueError(f"{source_id} must name one source")
    return records[0]


def source_record(record, source_root):
    source = Source(record, data=read_within(source_root, record["path"]))
    return source, {key: record[key] for key in ("id", "path", "revision", "sha256")}


def package_input(pack, inputs, key):
    entry = inputs[key]
    data = read_within(pack, entry["path"])
    if sha256(data) != entry["sha256"]:
        raise ValueError(f"{key} differs from the package manifest")
    return json.loads(data)


def part_identity(recipe, document, citation, devices, pinout_entry):
    if citation["sha256"] != devices["pack"]["sha256"]:
        raise ValueError("device pack differs from the selected device catalog")
    root = ET.fromstring("\n".join(document.lines))
    part = recipe["part"]
    matches = [node for node in root.iter() if (node.tag, node.get("Dname")) == ("device", part)
               or (node.tag, node.get("Dvariant")) == ("variant", part)]
    if len(matches) != 1:
        raise ValueError("device pack does not uniquely identify the orderable part")
    parents = {child: parent for parent in root.iter() for child in parent}
    node = matches[0]
    binding = devices["binding"]
    environment = f"environment[@name='{binding['environment']}']"
    selector = f"{environment}/{{{binding['namespace']}}}{binding['element']}/{binding['container']}/{binding['entry']}"
    while node is not None:
        declarations = [item for item in node.findall(selector)
                        if item.get(binding["kind_attribute"]) == pinout_entry["id"]]
        if declarations:
            if len(declarations) != 1 or declarations[0].get(binding["path_attribute"]) != pinout_entry["path"]:
                raise ValueError("device pack binds a different pinout to the part")
            return {"source": citation, "part": part, "descriptor": pinout_entry["path"]}
        node = parents.get(node)
    raise ValueError("device pack does not bind a pinout to the part")


def chip_graph(recipe, pinout, source, exclusions):
    package = pinout["characteristics"]["package_name"].value
    if package != recipe["package"]:
        raise ValueError("package identity does not match the pinout")
    pads = pinout["die_pads"].items
    positions = set(pinout["package_pins"].value)
    bonds, seen_positions = [], set()
    for bond in pinout["bonds"]:
        pad, position = bond["die_pad"].value, bond["position"].value
        if pad not in pads or position not in positions:
            raise ValueError(f"unresolved package bond {position} / {pad}")
        if (position, pad) in seen_positions:
            raise ValueError(f"duplicate package bond {position} / {pad}")
        seen_positions.add((position, pad))
        row = {"position": position, "pad": pad, "lines": [bond.start, bond.end]}
        pad_record = pads[pad]
        if pad_record.value.get("type") == "gpio":
            row["gpio"] = recipe["pad_name"].format(port=pad_record["port"].value, index=pad_record["index"].value)
            row["gpio_lines"] = [pad_record.start, pad_record.end]
        bonds.append(row)
    signals = []
    bonded = {row["pad"] for row in bonds}
    excluded = {(row["signal"], row["pad"]) for row in exclusions}
    seen = set()
    for row in pinout["signals"]:
        value = row.value
        pad, name = value["die_pad"], value["name"]
        if pad not in pads:
            raise ValueError(f"unresolved signal pad {pad}")
        if (name, pad) in excluded:
            seen.add((name, pad))
            continue
        if pad not in bonded:
            continue
        signal = {"pad": pad, "name": name, "instance": value["instance"],
                  "kind": value["function"]["type"], "lines": [row.start, row.end]}
        if "id" in value["function"]:
            signal["alternate"] = value["function"]["id"]
        signals.append(signal)
    if seen != excluded:
        raise ValueError("a declared signal exclusion is absent in this descriptor")
    return {"schema": "bkpt.physical-chip/1", "part": recipe["part"], "package": package,
            "source": source, "bonds": bonds, "signals": signals,
            "withheld": [row for row in exclusions if row["pad"] in bonded]}


def board_graph(recipe, netlist, source):
    if (netlist["pcb"].value, netlist["revision"].value) != (recipe["pcb"], recipe["revision"]):
        raise ValueError("PCB identity or revision does not match the netlist")
    nets, identifiers, contacts = [], set(), set()
    for row in netlist["nets"]:
        identifier = row["netId"].value
        if identifier in identifiers:
            raise ValueError(f"duplicate PCB net {identifier}")
        identifiers.add(identifier)
        members = []
        for member in row["net"]:
            owner, pin = member["reference"].value, member["pin"].value
            if not isinstance(owner, str) or not owner.strip() or not isinstance(pin, str) or not pin.strip():
                raise ValueError(f"invalid contact on PCB net {identifier}")
            if (owner, pin) in contacts:
                raise ValueError(f"ambiguous contact {owner}.{pin}")
            contacts.add((owner, pin))
            members.append({"reference": owner, "pin": pin, "lines": [member.start, member.end]})
        if not members:
            raise ValueError(f"PCB net {identifier} has no contacts")
        nets.append({"id": identifier, "name": row["netLabel"].value, "lines": [row.start, row.end], "contacts": members})
    if not any(owner == recipe["device_reference"] for owner, _ in contacts):
        raise ValueError("MCU instance missing from netlist")
    return {"schema": "bkpt.physical-board/1", "board": recipe["board"], "pcb": recipe["pcb"],
            "revision": recipe["revision"], "device": {key: recipe[key] for key in ("device_reference", "part", "package")},
            "source": source, "nets": nets}


def generate(pack, recipe, source_root):
    package = json.loads(read_within(pack, "knowledge-pack.json"))["inputs"]
    catalog = package_input(pack, package, "knowledge")

    def vendor_source(key, scope=None):
        record = one_source(catalog["sources"], recipe[key])
        if scope is not None and scope not in record["scopes"]:
            raise ValueError(f"{key} does not cover {scope}")
        path = (Path(recipe["catalog_sources"]) / record["path"]).as_posix()
        return source_record({**record, "path": path}, source_root)

    if recipe["kind"] == "chip":
        entry = package["physical_inventory"]
        inventory_source = Source({"id":"physical-inventory", **entry}, data=read_within(pack, entry["path"]))
        inventory = descriptor.parse(inventory_source)
        declaration = {"id": inventory_source.id, "revision": inventory["id"].value, **entry}
        exclusions = [{**row.value, "declaration": {"source": declaration, "lines": [row.start,row.end]}}
                      for row in (inventory.get("excluded_signals") or [])]
        devices = package_input(pack, package, "devices")
        binding = one_source(devices["sources"], recipe["pinout"])
        if devices["targets"].count(recipe["part"]) != 1:
            raise ValueError("device definitions do not bind this part to the selected pinout")
        pinout, source = vendor_source("pinout", recipe["part"])
        if binding["sha256"] != source["sha256"]:
            raise ValueError("device catalog and knowledge catalog identify different pinouts")
        result = chip_graph({**recipe, "pad_name": inventory["pad_name"].value}, descriptor.parse(pinout), source, exclusions)
        pack_file, pack_source = vendor_source("device_pack")
        result["part_identity"] = part_identity(recipe, pack_file, pack_source, devices, binding)
        result["device_catalog"] = {**package["devices"],
                                    "descriptors": [entry["id"] for entry in devices["sources"]]}
        return result
    if recipe["kind"] == "board":
        netlist, source = vendor_source("netlist", recipe["board"])
        result = board_graph(recipe, descriptor.parse(netlist), source)
        bom, citation = vendor_source("bom", recipe["board"])
        parts = [p for p in descriptor.parse(bom)["parts"]
                 if (p["pcb"].value, p["reference"].value) == (recipe["pcb"], recipe["device_reference"])]
        if len(parts) != 1 or parts[0]["part_number"].value != recipe["part"]:
            raise ValueError("bill of materials does not place the selected part at this reference")
        result["device"]["placement"] = {"source": citation, "lines": [parts[0].start, parts[0].end]}
        return result
    raise ValueError("unknown physical definition kind")


def composition(pack, target, source_root, manifest):
    """Only use physical definitions that reproduce their pinned design sources."""
    inputs = json.loads(read_within(pack, "knowledge-pack.json"))["inputs"]
    pair = []
    for kind, selected in (("chip", manifest["chip"]), ("board", manifest["board"])):
        recipe = json.loads(read_within(pack, selected["recipe"]))
        entry = inputs["physical_chip"] if kind == "chip" else inputs["physical_boards"][target["board"]]
        data = read_within(pack, selected["definition"])
        if selected["definition"] != entry["path"] or sha256(data) != entry["sha256"]:
            raise ValueError(f"physical {kind} differs from the package manifest")
        value = json.loads(data)
        if recipe["kind"] != kind or value != generate(pack, recipe, source_root):
            raise ValueError(f"physical {kind} does not reproduce its pinned inputs")
        pair.append(value)
    chip, board = pair
    if (chip["part"], chip["package"], board["board"]) != (target["part"], target["package"], target["board"]):
        raise ValueError("physical definitions do not describe the firmware target")
    device = board["device"]
    if (device["part"], device["package"]) != (chip["part"], chip["package"]):
        raise ValueError("PCB device differs from packaged chip")
    pins = {b["position"] for b in chip["bonds"]}
    positions = {p["pin"] for net in board["nets"] for p in net["contacts"] if p["reference"] == device["device_reference"]}
    if not positions <= pins:
        raise ValueError("PCB references a position absent from the selected chip")
    return chip, board


def main():
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("--package", required=True, type=Path)
    args.add_argument("--recipe", required=True, type=Path)
    args.add_argument("--source-root", required=True, type=Path)
    args.add_argument("--out", required=True, type=Path)
    options = args.parse_args()
    result = generate(options.package, json.loads(options.recipe.read_bytes()), options.source_root)
    with options.out.open("x", encoding="utf-8", newline="\n") as output:
        json.dump(result, output, indent=2)
        output.write("\n")


if __name__ == "__main__":
    main()
