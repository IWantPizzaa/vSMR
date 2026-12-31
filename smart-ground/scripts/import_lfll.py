#!/usr/bin/env python3
"""Build the native LFLL Smart Ground data set from the bundled AVISO and pinned Ramp Agent stands.

The taxi network is made of the centrelines already drawn in vSMR/data/AVISO/LFLL.geojson.
Taxiway edges, stand markings and runway line-up curves drawn on the same layer are left out.
Requires Python 3.10+ and Shapely 2 (pip install -r scripts/requirements-data.txt).
"""
from __future__ import annotations

import argparse
from collections import defaultdict
import hashlib
import json
import math
from pathlib import Path
import re
import urllib.request

from shapely.geometry import LineString, Point, Polygon
from shapely.ops import nearest_points, unary_union

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT.parent / "vSMR" / "data"
AVISO = DATA / "AVISO" / "LFLL.geojson"
OUT = DATA / "SmartGround"
SOURCES = ROOT / "data-sources"
RAMP_COMMIT = "93d6790e28d3597d85a119e1974591827a811005"
RAMP_URL = f"https://raw.githubusercontent.com/vaccfr/RampAgent-Config/{RAMP_COMMIT}/airports/LFLL.json"
# Must match the LFLL entry of vSMR/src/smart_ground/SmartGroundAirports.hpp.
ORIGIN = (5.081111, 45.725556)
SCALE_X = 111320 * math.cos(math.radians(ORIGIN[1]))

# Reviewed against the pinned AVISO: index of each line of the "Taxiways" layer.
# Edges, stand arrows and the pieces that only follow a runway are not taxi routes.
CENTRELINES = [
    13, 12, 14, 11, 18, 33, 36, 23, 9, 24, 25, 37, 39, 42, 15, 22, 10, 57, 51, 53, 7, 64, 66, 60, 58, 70, 73, 93, 8, 75,
    2, 0, 1, 6, 16, 20, 21, 28, 30, 32, 35, 40, 41, 43, 44, 45, 46, 47, 48, 49, 50, 52, 54, 55, 56, 59, 61, 62, 63, 65,
    67, 68, 69, 71, 72, 74, 77, 94, 95, 98, 119, 120,
]
AXIS_NAMES = {
    8: "K3", 10: "TM", 11: "T", 12: "T", 13: "T", 15: "A2", 22: "S6", 24: "A9", 25: "B9", 37: "A5",
    39: "V5", 42: "V4", 58: "TB", 61: "R1", 62: "R1", 70: "TN1", 73: "TN3", 93: "K1",
}
# Straight links missing from the drawing: the 17R/35L crossing between A9 and B9, then the ends of the stand E exits.
LINKS = [((24, -1), (25, 0), "B9"), ((0, -1), (8, -1), "K3"), ((1, -1), (8, -1), "K3")]
MAIN = {"T"}
CONNECTORS = {"TN1", "TN2", "TN3", "TB", "TC", "TD", "TL", "TJ", "TM", "K1", "K3", "A1", "A2", "A3", "A4", "A5", "A6", "A8", "A9", "S6"}
APRONS = {"R1", "R2", "R3", "R4"}
# Recorded Lyon sessions: traffic joins T at the first exit instead of following the apron.
APRON_WEIGHT = 1.6
STAND_LINK = 960  # line number given to the lead-ins
# Rapid exits: they are only used away from the runway.
EXITS_ONLY = {"V4": 1, "V5": 1, "V6": -1, "V8": -1}  # sign of the northing on the way out
# Taxilanes where each stand is entered and pushed back, before the wording of its own Ramp Agent remark.
STAND_LANES = {
    "A": ["TA orange"], "B1": ["TB"], "B": ["R1"], "C1": ["R1"], "C2": ["R1", "R2"], "C4": ["R2"], "C6": ["R2"], "C8": ["R2", "R3"],
    "D2": ["R3"], "D4": ["R3", "R4"], "D6": ["R4"], "E": ["R2"], "G": ["Taxiway"], "J": ["TJ"], "K": ["TL"], "L": ["TL"], "M": ["TM"],
    "N1": ["TN1"], "N2": ["TN2"], "N3": ["TN2"], "N4": ["TN3"],
}
# Stands left forwards on the far side of the one they are entered from.
DRIVE_THROUGH = {"N1": ["TN2"], "N2": ["TN1"], "N3": ["TN3"], "N4": ["TN2"]}
# Painted exits of the E stands: index of the line and of its first point.
PAINTED_EXITS = {"E11": 93, "E13": 0, "E15": 1, "E17": 2}
# Maximum wingspan in metres, GMC 01/02 and AD 2.8.
WINGSPAN = {"TN1": 36, "TN2": 36, "TN3": 36, "TB": 36, "K1": 36, "K3": 36, "TC": 65, "TD": 65, "TJ": 79, "TL": 80, "TM": 80, "A2": 52, "A5": 52, "V5": 52}
# GMC 03/04: the only taxiways open to AN124, A380 and B748.
CODE_F = {"A1", "A3", "A8", "A9", "T", "TJ", "TL", "TM", "R3"}
DEPARTURES = {"35L": ["A9", "A8", "A6", "A5", "A4"], "17R": ["A3", "A1", "A2", "A4"], "35R": ["B9"], "17L": ["B3", "B4"]}
ARRIVALS = {"35R": ["V5", "V4", "B4", "B3"], "35L": ["A5", "A4", "A3", "A2", "A1", "A6"], "17L": ["V6", "V8", "B9"], "17R": ["A6", "A8", "A9", "A5", "A4"]}
FACING = {"N": 0, "E": 90, "S": 180, "W": 270}


def xy(lon: float, lat: float) -> tuple[float, float]:
    return ((lon - ORIGIN[0]) * SCALE_X, (lat - ORIGIN[1]) * 111320)


def geographic(x: float, y: float) -> dict:
    return {"x": round(x, 3), "y": round(y, 3), "lat": round(ORIGIN[1] + y / 111320, 8), "lon": round(ORIGIN[0] + x / SCALE_X, 8)}


def taxiway_name(line: int, x: float, y: float, cross: float) -> str:
    """Name of the piece of `line` around (x, y). `cross`: metres east of the 17R/35L axis."""
    if line == 14:
        return "A1" if y > 2290 else "T"
    if line == 18:
        return "A3" if cross < 0 else "B3"
    if line == 33:
        return "TN2" if x < 172 else "A4" if cross < 0 else "B4"
    if line == 36:
        return "A6" if cross < 0 else "B6"
    if line == 23:
        return "A8" if cross < 0 else "B8" if x < 790 else "V8"
    if line == 9:
        return "Y" if y < -612 else "V6"
    if line == 51:
        return "R3" if y < -983 and x < 0 else "TL" if x < 255 else "Taxiway"
    if line == 53:
        return "TJ" if -75 < x < 292 else "Taxiway"
    if line == 7:
        return "R4" if x < -108 else "Taxiway"
    if line == 57:
        return "Taxiway" if y > -350 or y < -958 else "R1" if y > -640 else "R2"
    if line == 60:  # the loop drawn from TB to T, TC and back
        return "TC" if y < -318 and 150 < x < 215 else "TB" if x < 150 and y > -268 else "R1" if x < 150 else "Taxiway"
    if line == 64:
        return "TD" if x < 200 else "Taxiway"
    return AXIS_NAMES.get(line, "Taxiway")


class Strip:
    """A runway seen as an axis: metres along from its south threshold and metres east of it."""

    def __init__(self, names: list[str], thresholds: list[list[float]]):
        self.names = names
        north, south = (xy(*point) for point in thresholds)
        self.origin, self.length = south, math.dist(north, south)
        self.dir = ((north[0] - south[0]) / self.length, (north[1] - south[1]) / self.length)

    def place(self, x: float, y: float) -> tuple[float, float]:
        dx, dy = x - self.origin[0], y - self.origin[1]
        return dx * self.dir[0] + dy * self.dir[1], dx * self.dir[1] - dy * self.dir[0]


class Network:
    """Joins the drawn lines at their ends: every end moves onto the line it touches, at most 3 metres away."""

    def __init__(self) -> None:
        self.pieces: list[tuple[int, list[tuple[float, float]], str]] = []
        self.moves: list[float] = []

    def shape(self):
        return unary_union([LineString(points) for _, points, _ in self.pieces])

    def add(self, line: int, source: LineString, name: str = "") -> None:
        if not self.pieces:
            self.pieces.append((line, list(source.coords), name))
            return
        known = self.shape()
        rest = source.difference(known.buffer(0.8))
        for piece in getattr(rest, "geoms", [rest]):
            if piece.length < 4:
                continue
            points = list(piece.coords)
            for end in (0, -1):
                point = Point(points[end])
                gap = known.distance(point)
                if gap > 3:
                    continue
                # Vertices next to the joint would leave a kink sharp enough to look like a turn.
                while len(points) > 2 and math.dist(points[end], points[1 if end == 0 else -2]) < 6:
                    points.pop(1 if end == 0 else -2)
                joint = nearest_points(known, point)[0]
                self.moves.append(gap)
                points[end] = (joint.x, joint.y)
            self.pieces.append((line, points, name))

    def graph(self, marks: list[Point]) -> tuple[list[tuple[float, float]], list[tuple[int, int, int, str]]]:
        nodes: list[tuple[float, float]] = []

        def node(point: tuple[float, float]) -> int:
            for i, other in enumerate(nodes):
                if math.dist(point, other) < 1.2:
                    return i
            nodes.append(point)
            return len(nodes) - 1

        shapes = [LineString(points) for _, points, _ in self.pieces]
        ends = marks + [Point(points[end]) for _, points, _ in self.pieces for end in (0, -1)]
        edges = []
        own: dict = {}
        for (line, points, name), shape in zip(self.pieces, shapes):
            if line == STAND_LINK:
                # Neighbouring lead-ins overlap on the drawing. Only their end belongs to the taxi network.
                stand = name.split(":")[0]
                for point in points[:-1]:
                    if (stand, point) not in own:
                        own[stand, point] = len(nodes)
                        nodes.append(point)
                chain = [own[stand, point] for point in points[:-1]] + [node(points[-1])]
                edges += [(line, a, b, name) for a, b in zip(chain, chain[1:])]
                continue
            stops = {shape.project(Point(p)) for p in points} | {shape.project(end) for end in ends if shape.distance(end) < 0.05}
            chain = []
            for distance in sorted(stops):
                point = shape.interpolate(distance)
                index = node((point.x, point.y))
                if not chain or chain[-1] != index:
                    chain.append(index)
            edges += [(line, a, b, name) for a, b in zip(chain, chain[1:])]
        return nodes, edges


def heading(a: tuple[float, float], b: tuple[float, float]) -> float:
    return math.degrees(math.atan2(b[0] - a[0], b[1] - a[1])) % 360


def apart(a: float, b: float) -> float:
    return abs((a - b + 540) % 360 - 180)


def pushbacks(remark: str, lanes: list[str]) -> list[dict]:
    """"Push S R1/Push N R2" -> facing south on R1, or facing north on R2."""
    out: list[dict] = []
    for part in re.split(r"/(?=\s*(?:Short )?Push)", remark):
        found = re.search(r"Push\s+((?:[NSEW]/)*[NSEW])\b(?:\s+on)?\s*((?:R\d|T[BJLM])(?:/R\d)*)?", part)
        if found:
            for facing in found[1].split("/"):
                out.append({"facing": facing, "taxilanes": found[2].split("/") if found[2] else []})
        elif "Orange" in part or "Blue" in part:
            out.append({"facing": "", "taxilanes": ["TA orange"] + (["TA blue"] if "Blue" in part else [])})
    named = [lane for option in out for lane in option["taxilanes"]]
    for option in out:
        option["taxilanes"] = option["taxilanes"] or named[-1:] or lanes
    return out


def stand_links(name: str, stand: dict, at: Point, lead_ins: list[LineString], lanes: dict[str, list[LineString]], taxiways: list[LineString]) -> dict:
    """Joins a stand to its taxilane along its own painted lead-in, extended to the taxilane."""
    long = [line for line in lead_ins if line.length > 25 and line.distance(at) < 3]
    dashes = [line for line in lead_ins if 5 < line.length <= 25 and line.distance(at) < 12]
    aligned = [line for line in dashes if LineString([_beyond(line, -40), _beyond(line, 40)]).distance(at) < 3]
    line = min(long or aligned or [item for item in lead_ins if item.distance(at) < 8], key=lambda item: item.distance(at))
    axis = heading(line.coords[0], line.coords[-1])
    family = name[:2] if name[:2] in STAND_LANES else name[0]

    def join(names: list[str]) -> list[tuple[float, float]]:
        wanted = unary_union([part for lane in names for part in lanes[lane]])
        best: tuple[float, list[tuple[float, float]]] | None = None
        for sense in (axis, axis + 180):
            far = (at.x + 125 * math.sin(math.radians(sense)), at.y + 125 * math.cos(math.radians(sense)))
            hit = LineString([(at.x, at.y), far]).intersection(wanted)
            if not hit.is_empty:
                point = nearest_points(hit, at)[0]
                if best is None or at.distance(point) < best[0]:
                    best = (at.distance(point), [(at.x, at.y), (point.x, point.y)])
        if best:
            return best[1]
        # The taxilane bends away: leave the lead-in at its end and take the shortest way to the taxilane.
        ends = [(at.x + 45 * math.sin(math.radians(sense)), at.y + 45 * math.cos(math.radians(sense))) for sense in (axis, axis + 180)]
        end = min(ends, key=lambda point: wanted.distance(Point(point)))
        point = nearest_points(wanted, Point(end))[0]
        return [(at.x, at.y), end, (point.x, point.y)]

    remarks = " / ".join(dict.fromkeys(stand.get("Remark", {}).values()))
    entry = join(STAND_LANES[family])
    links = [{"points": entry, "use": "both"}]
    pushes = []
    if name in PAINTED_EXITS:
        painted = taxiways[PAINTED_EXITS[name]].coords
        links = [{"points": entry, "use": "arrival"}, {"points": [(at.x, at.y), min((painted[0], painted[-1]), key=lambda p: math.dist(p, (at.x, at.y)))], "use": "departure"}]
    elif family in DRIVE_THROUGH:
        links = [{"points": entry, "use": "arrival"}, {"points": join(DRIVE_THROUGH[family]), "use": "departure"}]
    for option in pushbacks(remarks, STAND_LANES[family]):
        points = join(option["taxilanes"])
        known = min(links, key=lambda link: math.dist(link["points"][-1], points[-1]))
        if math.dist(known["points"][-1], points[-1]) < 20:
            points = known["points"]
        else:
            links.append({"points": points, "use": "departure"})
        if not any(other["facing"] == option["facing"] and other["joint"] == points[-1] for other in pushes):
            pushes.append({**option, "joint": points[-1]})
    return {"name": name, "at": at, "links": links, "pushbacks": pushes, "remark": remarks}


def _beyond(line: LineString, distance: float) -> tuple[float, float]:
    a, b = line.coords[0], line.coords[-1]
    length = math.dist(a, b)
    base = b if distance > 0 else a
    return base[0] + (b[0] - a[0]) / length * distance, base[1] + (b[1] - a[1]) / length * distance


def holding_points(bars: list[Polygon], red: list[LineString], labels: list[tuple[str, Point]], network: Network, west: Strip, east: Strip) -> list[dict]:
    """Where taxiways cross a painted runway stop bar or an intermediate holding line."""
    out = []
    for line, points, name in network.pieces:
        if line >= 900:
            continue
        shape = LineString(points)

        def add(marking, kind: str) -> None:
            touch = marking.buffer(2.5 if kind == "runway" else 4).intersection(shape)
            if touch.is_empty:
                return
            at = shape.interpolate(shape.project(touch.centroid))
            cross_west, cross_east = west.place(at.x, at.y)[1], east.place(at.x, at.y)[1]
            # The fillets of a taxiway cross its stop bar too: the bar has one name.
            label = name or taxiway_name(line, at.x, at.y, cross_west)
            out.append({"at": (at.x, at.y), "name": label, "kind": kind, "strip": "west" if abs(cross_west) < 140 else "east", "line": line})

        for bar in bars:
            add(bar, "runway")
        for mark in red:
            if mark.length < 12:
                add(mark, "intermediate")
    # Named on the chart, without a line on the drawing.
    for name, at in labels:
        if name in ("T4", "S6-N", "S6-S", "Y"):
            shape = min((LineString(points) for line, points, _ in network.pieces if line < 900 and taxiway_name(line, *points[len(points) // 2], 0) == name.split("-")[0].rstrip("4")), key=lambda item: item.distance(at))
            point = shape.interpolate(shape.project(at))
            out.append({"at": (point.x, point.y), "name": name, "kind": "intermediate", "strip": "west", "line": 0})
    # The rapid exits without a stop bar are vacated 90 metres from the runway.
    for name in ("V4", "V6", "V8"):
        for line, points, _ in network.pieces:
            shape = LineString(points)
            steps = [shape.interpolate(k) for k in range(int(shape.length))]
            clear = [p for a, p in zip(steps, steps[1:]) if (east.place(a.x, a.y)[1] + 90) * (east.place(p.x, p.y)[1] + 90) <= 0 and line < 900 and taxiway_name(line, p.x, p.y, west.place(p.x, p.y)[1]) == name]
            if clear:
                out.append({"at": (clear[0].x, clear[0].y), "name": name, "kind": "vacated", "strip": "east", "line": line})
    return out


def read_ramp(refresh: bool) -> tuple[dict, bytes]:
    path = SOURCES / "lfll-ramp-agent.json"
    if refresh or not path.exists():
        SOURCES.mkdir(exist_ok=True)
        request = urllib.request.Request(RAMP_URL, headers={"User-Agent": "SmartGround-offline-import/1.0"})
        with urllib.request.urlopen(request, timeout=60) as response:
            raw = response.read()
        json.loads(raw)
        path.write_bytes(raw)
    raw = path.read_bytes()
    return json.loads(raw), raw


def build(refresh: bool = False) -> dict[str, dict]:
    raw_aviso = AVISO.read_bytes()
    aviso = json.loads(raw_aviso.decode("utf-8-sig"))
    ramp, raw_ramp = read_ramp(refresh)

    def layer(category: str) -> list[LineString]:
        return [LineString([xy(*p) for p in line]) for f in aviso["features"] if f["properties"]["category"] == category and f["geometry"]["type"] == "MultiLineString" for line in f["geometry"]["coordinates"]]

    taxiways, lead_ins = layer("Taxiways"), layer("Stand entry lines")
    west, east = (Strip(r["ends"], r["thresholds"]) for r in aviso["metadata"]["runways"])
    network = Network()
    for line in CENTRELINES:
        network.add(line, taxiways[line])
    for k, category in enumerate(["Orange taxiway guidance lines", "Blue taxiway guidance lines"]):
        for part in layer(category):
            network.add(900 + k, part, ["TA orange", "TA blue"][k])
    for (a, i), (b, j), name in LINKS:
        network.pieces.append((950, [taxiways[a].coords[i], taxiways[b].coords[j]], name))
    # Stand E17 leaves straight ahead to TL.
    exit_e17 = taxiways[2].coords[-1]
    joint = nearest_points(taxiways[51], Point(exit_e17))[0]
    network.pieces.append((950, [exit_e17, (joint.x, joint.y)], "Taxiway"))

    # The stands join their taxilane along their own axis.
    lanes: dict[str, list[LineString]] = defaultdict(list)
    for line, points, name in network.pieces:
        shape = LineString(points)
        steps = max(1, round(shape.length / 5))
        previous = None
        run: list[tuple[float, float]] = []
        for k in range(steps + 1):
            point = shape.interpolate(k / steps, normalized=True)
            label = name or taxiway_name(line, point.x, point.y, west.place(point.x, point.y)[1])
            if label != previous and run:
                if len(run) > 1:
                    lanes[previous].append(LineString(run))
                run = run[-1:]
            run.append((point.x, point.y))
            previous = label
        if len(run) > 1:
            lanes[previous].append(LineString(run))
    stands = []
    for name, stand in ramp["Stands"].items():
        lat, lon, _ = map(float, stand["Coordinates"].split(":"))
        stands.append(stand_links(name, stand, Point(xy(lon, lat)), lead_ins, lanes, taxiways))
    for stand in stands:
        for link in stand["links"]:
            network.pieces.append((STAND_LINK, link["points"], f"@{stand['name']}:{link['use']}"))

    bars = [Polygon([xy(*p) for p in f["geometry"]["coordinates"][0]]) for f in aviso["features"] if f["properties"]["category"] == "Stopbars"]
    names = [(f["properties"]["name"], Point(xy(*f["geometry"]["coordinates"]))) for f in aviso["features"] if f["properties"]["category"] == "Taxiways" and f["geometry"]["type"] == "Point"]
    holds = holding_points(bars, layer("Red taxiway guidance lines"), names, network, west, east)
    nodes, raw_edges = network.graph([Point(hold["at"]) for hold in holds])
    ids = [f"ll:{i}" for i in range(len(nodes))]
    edges, names_by_edge, counts, seen = [], {}, defaultdict(int), set()
    parking_rules: dict[str, list[str]] = {"arrival": [], "departure": []}
    for line, a, b, name in raw_edges:
        kind = "parking_position" if line == STAND_LINK else "taxiway"
        if (min(a, b), max(a, b), kind) in seen:
            continue
        seen.add((min(a, b), max(a, b), kind))
        mid = ((nodes[a][0] + nodes[b][0]) / 2, (nodes[a][1] + nodes[b][1]) / 2)
        cross_west, cross_east = west.place(*mid)[1], east.place(*mid)[1]
        axis = heading((0, 0), west.dir)
        along = min(apart(heading(nodes[a], nodes[b]), axis), apart(heading(nodes[a], nodes[b]), axis + 180)) < 35
        if kind == "taxiway" and (abs(cross_east) < 26 or abs(cross_west) < 26 and along):
            kind = "runway"
        identifier = f"aviso:{line}:{counts[line]}"
        counts[line] += 1
        label = name
        if kind == "parking_position":
            label, use = name[1:].split(":")
            if use != "both":
                parking_rules[use].append(identifier)
        elif not name:
            label = taxiway_name(line, *mid, cross_west)
        names_by_edge[identifier] = label
        edges.append({"id": identifier, "from": ids[a], "to": ids[b], "length": round(math.dist(nodes[a], nodes[b]), 4), "name": label, "kind": kind, "sourceLine": line})

    def find(point: tuple[float, float]) -> int:
        return min(range(len(nodes)), key=lambda i: math.dist(nodes[i], point))

    around = defaultdict(list)
    for edge in edges:
        around[edge["from"]].append(edge)
        around[edge["to"]].append(edge)

    def turned(edge: dict, node: str) -> float:
        """Heading of an edge when leaving `node`."""
        a, b = (edge["from"], edge["to"]) if edge["from"] == node else (edge["to"], edge["from"])
        return heading(nodes[int(a[3:])], nodes[int(b[3:])])

    def named(names: set[str]) -> list[str]:
        return [e["id"] for e in edges if e["kind"] == "taxiway" and e["name"].split(" ")[0] in names]

    locations, operational, access, clearance = [], [], [], []
    place = lambda i: {"nodeId": ids[i], **geographic(*nodes[i])}
    for stand in stands:
        locations.append({"id": f"stand:{stand['name']}", "name": stand["name"], "kind": "stand", **place(find((stand["at"].x, stand["at"].y)))})
    positions = {}
    for hold in holds:
        node = find(hold["at"])
        strip = west if hold["strip"] == "west" else east
        if hold["kind"] == "runway":
            for edge in around[ids[node]]:
                other = edge["to"] if edge["from"] == ids[node] else edge["from"]
                if abs(strip.place(*nodes[int(other[3:])])[1]) < abs(strip.place(*nodes[node])[1]):
                    clearance.append({"id": f"runway-hold:{ids[node]}:{edge['id']}", "nodeId": ids[node], "toEdgeId": edge["id"], "configuration": "both", "kind": "runway-entry", "runway": "/".join(strip.names), "sourceIds": ["sia-lfll-gmc", "aviso-lfll"]})
        if hold["name"] == "Taxiway":
            continue
        side = "west" if strip.place(*nodes[node])[1] < 0 else "east"
        positions.setdefault((hold["name"], hold["strip"], side) if hold["kind"] != "intermediate" else (hold["name"],), node)
        key = f"hold:{hold['name']}:{hold['strip']}:{side}" if hold["kind"] == "runway" else f"hold:{hold['name']}"
        if hold["kind"] != "vacated" and not any(item["id"] == key for item in locations):
            label = "T6" if hold["kind"] == "intermediate" and nodes[node][1] < -1200 and hold["name"] == "T" else hold["name"]
            if label == "T":
                label = "T3" if nodes[node][1] > 0 else "T5"
            key = key if hold["kind"] == "runway" else f"hold:{label}"
            if not any(item["id"] == key for item in locations):
                locations.append({"id": key, "name": label, "kind": "holding_point", "type": hold["kind"], **place(node)})
    configuration = lambda runway: "north" if runway.startswith("35") else "south"
    strip_of = {"35L": "west", "17R": "west", "35R": "east", "17L": "east"}
    for role, table in (("departure", DEPARTURES), ("arrival", ARRIVALS)):
        for runway, names in table.items():
            for name in names:
                node = positions[(name, strip_of[runway], "west")]
                location = f"operation:{role}:{runway}:{name}"
                operational.append({"id": location, "name": f"{runway} {name}", "kind": "holding_point", "runway": runway, "connector": name, "role": role, "configuration": configuration(runway), **place(node)})
                access.append({"locationId": location, "runway": runway, "role": role, "configuration": configuration(runway), "connector": name, "sourceIds": ["sia-lfll-gmc", "aviso-lfll"], "pprRequired": False})

    forward, reverse = [], []
    for edge in edges:
        sign = EXITS_ONLY.get(edge["name"])
        if edge["kind"] == "taxiway" and sign:
            north = nodes[int(edge["to"][3:])][1] - nodes[int(edge["from"][3:])][1]
            (forward if north * sign > 0 else reverse).append(edge["id"])
    rule = lambda identifier, chosen, source, **more: {"id": identifier, "edgeIds": chosen, "configuration": "both", "sourceIds": [source], **more}
    operation_rules = [
        rule("exit-only:forward", forward, "sia-lfll-gmc", direction="forward"),
        rule("exit-only:reverse", reverse, "sia-lfll-gmc", direction="reverse"),
        rule("stand-exit-only", parking_rules["departure"], "ramp-agent-lfll", movement="arrival"),
        rule("stand-entry-only", parking_rules["arrival"], "ramp-agent-lfll", movement="departure"),
    ]
    spans = defaultdict(set)
    for name, span in WINGSPAN.items():
        spans[span].add(name)
    aircraft_rules = [rule(f"wingspan-{span}", named(names), "sia-lfll-gmc", condition={"wingspanMetres": {"gt": span}}) for span, names in sorted(spans.items())]
    aircraft_rules.append(rule("code-f-taxiways", [e["id"] for e in edges if e["kind"] == "taxiway" and e["name"] != "Taxiway" and e["name"].split(" ")[0] not in CODE_F], "sia-lfll-gmc", condition={"typeCodes": ["A124", "A388", "B748"], "wingspanMetres": {"gt": 65}}))

    axes = [{"id": name, "name": name, "role": role, **({"weight": APRON_WEIGHT} if name in APRONS else {}), "edgeIds": named({name})} for role, names in (("main", MAIN), ("connector", CONNECTORS), ("apron", APRONS | {"TA"})) for name in sorted(names)]
    zone = lambda identifier, title, letters, names: {"id": identifier, "name": title, "standIds": [f"stand:{s['name']}" for s in stands if s["name"][0] in letters], "edgeIds": named(names), "portalEdgeIds": []}
    zones = [zone("apron:main", "Aires B à L", "BCDEJKL", APRONS), zone("apron:west", "Aire A", "A", {"TA"})]

    push_list = []
    for stand in stands:
        for option in stand["pushbacks"]:
            for facing in [option["facing"]] if option["facing"] else ["E", "W"]:
                # Taxilane ahead of the nose; where it ends at the stand, the tail is pushed further along it.
                # "Push E R3/R4" at L19 names the taxilane under the tail: the nose is on the usual one.
                for point, lanes_ahead in ((option["joint"], option["taxilanes"]), (stand["links"][0]["points"][-1], STAND_LANES[stand["name"][:2] if stand["name"][:2] in STAND_LANES else stand["name"][0]])):
                    joint = find(point)
                    ahead = [(0 if start == ids[joint] else math.dist(nodes[int(start[3:])], nodes[joint]), apart(turned(e, start), FACING[facing]), start, e["id"])
                             for e in edges if e["kind"] == "taxiway" for start in (e["from"], e["to"]) if start == ids[joint] or e["name"] in lanes_ahead]
                    ahead = [item for item in ahead if item[0] < 80 and item[1] < 60]
                    if ahead:
                        break
                else:
                    raise SystemExit(f"{stand['name']}: no taxilane facing {facing}")
                _, _, start, edge_id = min(ahead)
                push_list.append({"standId": f"stand:{stand['name']}", "facing": facing, "taxilanes": option["taxilanes"], "nodeId": start, "edgeId": edge_id})

    ramp_source = {"id": "ramp-agent-lfll", "title": "Ramp Agent LFLL stands", "url": f"https://github.com/vaccfr/RampAgent-Config/blob/{RAMP_COMMIT}/airports/LFLL.json", "sha256": hashlib.sha256(raw_ramp).hexdigest()}
    aviso_source = {"id": "aviso-lfll", "title": "Bundled vSMR LFLL AVISO", "file": "vSMR/data/AVISO/LFLL.geojson", "license": "GPL-3.0-only", "sha256": hashlib.sha256(raw_aviso.replace(b"\r\n", b"\n")).hexdigest()}
    chart_source = {"id": "sia-lfll-gmc", "title": "SIA AIP France, AD 2 LFLL (2.8, 2.9, 2.20, GMC 01 à 03, APDC 01)", "effectiveDate": "2026-12-24"}
    labels = [{"name": f["properties"]["name"], "kind": "annotation", **geographic(*xy(*f["geometry"]["coordinates"]))} for f in aviso["features"] if f["geometry"]["type"] == "Point" and f["properties"]["category"] == "Taxiways"]
    graph = {
        "nodes": [{"id": ids[i], **geographic(*point)} for i, point in enumerate(nodes)], "edges": edges, "locations": locations, "labels": labels,
        "metadata": {
            "airport": "LFLL", "name": "Lyon Saint-Exupéry", "schemaVersion": 1, "origin": {"lon": ORIGIN[0], "lat": ORIGIN[1]},
            "projection": f"Local equirectangular metres: x=(lon-{ORIGIN[0]})*111320*cos({ORIGIN[1]}deg), y=(lat-{ORIGIN[1]})*111320",
            "sources": [aviso_source, ramp_source],
            "notes": ["Line ends are moved onto the line they touch by at most 3 metres.", "Painted lead-ins stop short of the taxilane: they are extended along their own axis.", "The runway crossing between A9 and B9, and the ends of the E13, E15 and E17 exits, are straight links added to the drawing."],
            "largestJointMetres": round(max(network.moves), 2),
        },
    }
    head = {"version": 1, "airport": "LFLL", "effectiveDate": "2026-12-24", "reviewDate": "2026-12-30", "dataSha256": hashlib.sha256(encode(graph)).hexdigest(), "sources": [chart_source, aviso_source, ramp_source]}
    return {
        "lfll": graph,
        "lfll_operations": {**head, "edgeRules": operation_rules, "turnRules": [], "forbidUnmarkedSyntheticTurns": True, "forbidUTurns": True, "restrictParkingToEndpoints": True, "clearanceRules": clearance, "priorityRules": [], "operationalLocations": operational, "runwayAccess": access, "runwayUse": {"north": {"departure": ["35L"], "arrival": ["35R"]}, "south": {"departure": ["17R"], "arrival": ["17L"]}}, "pushbacks": push_list},
        "lfll_corridors": {**head, "axes": axes, "zones": zones, "flowPolicies": [], "edgeRules": [rule("k-departures-only", named({"K1", "K3"}), "sia-lfll-gmc", movement="arrival")], "specialAreas": []},
        "lfll_aircraft_restrictions": {**head, "edgeRules": aircraft_rules, "turnRules": []},
    }


def encode(document: dict) -> bytes:
    """One record per line keeps the file small and its changes readable."""
    parts = []
    for key, value in document.items():
        text = json.dumps(value, ensure_ascii=False, separators=(",", ":"))
        if isinstance(value, list) and value and isinstance(value[0], dict):
            text = "[\n" + ",\n".join(json.dumps(item, ensure_ascii=False, separators=(",", ":")) for item in value) + "\n]"
        parts.append(f"{json.dumps(key)}:{text}")
    return ("{\n" + ",\n".join(parts) + "\n}\n").encode("utf-8")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--refresh", action="store_true", help="download the pinned Ramp Agent file again")
    parser.add_argument("--check", action="store_true", help="fail when the committed files differ")
    options = parser.parse_args()
    stale = []
    for name, document in build(options.refresh).items():
        path = OUT / f"{name}.json"
        data = encode(document)
        if options.check:
            if not path.exists() or path.read_bytes().replace(b"\r\n", b"\n") != data:
                stale.append(path.name)
        else:
            path.write_bytes(data)
            print(f"{path.name}: {len(data)} bytes, " + ", ".join(f"{len(v)} {k}" for k, v in document.items() if isinstance(v, list) and v))
    if stale:
        raise SystemExit("Out of date: " + ", ".join(stale))


if __name__ == "__main__":
    main()
