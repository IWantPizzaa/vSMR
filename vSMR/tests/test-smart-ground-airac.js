"use strict";

// Read-only. Run from any working directory, optionally with --aviso <next LFPG.geojson>.
const assert = require("node:assert/strict");
const { createHash } = require("node:crypto");
const fs = require("node:fs");
const path = require("node:path");
const { isDeepStrictEqual, TextDecoder } = require("node:util");

const data = path.join(__dirname, "../data");
const decoder = new TextDecoder("utf-8", { fatal: true, ignoreBOM: true });
const text = file => decoder.decode(fs.readFileSync(file));
const parse = value => JSON.parse(value.replace(/^\uFEFF/, ""));
const read = file => parse(text(file));
const digest = value => createHash("sha256").update(value.replace(/\r\n/g, "\n")).digest("hex");
const distance = (a, b) => Math.hypot((a.lon - b.lon) * 73020, (a.lat - b.lat) * 111320);
const summary = names => names.slice(0, 6).join(", ") + (names.length > 6 ? " ..." : "");

function verifyDigest(value, expected, file) {
  // Match the native runtime. Only Git's CRLF checkout conversion is normalized.
  assert(typeof expected === "string" && digest(value) === expected.toLowerCase(), file + " graph SHA-256 mismatch");
}

function loadBundle(dir, separator) {
  const raw = text(path.join(dir, "lfpg.json"));
  const result = { graph: parse(raw) };
  for (const key of ["operations", "corridors", "aircraft_restrictions"]) {
    const file = path.join(dir, ["lfpg", ...key.split("_")].join(separator) + ".json");
    const rules = read(file);
    verifyDigest(raw, rules.dataSha256, file);
    assert(rules.airport === "LFPG" && rules.version === 1, file + " invalid airport or schema");
    result[key] = rules;
  }
  return result;
}

function parity(native, web) {
  // Compare parsed values so object key order and indentation have no effect.
  for (const key of Object.keys(native))
    assert(isDeepStrictEqual(native[key], web[key]), "Native/web content differs for " + key);
}

function index(values, label, key = "id") {
  assert(Array.isArray(values), "Missing " + label);
  const ids = new Map();
  for (const row of values) {
    const id = row[key];
    assert(typeof id === "string" && id.trim() && !ids.has(id), "Missing or duplicate " + label + " " + id);
    ids.set(id, row);
  }
  return ids;
}

function references(ids, valid, owner) {
  assert(Array.isArray(ids), owner + " invalid reference list");
  for (const id of ids) assert(valid.has(id), owner + " unknown reference " + id);
}

function checkGraph({ graph, operations: ops, corridors, aircraft_restrictions: aircraft }) {
  assert(graph.metadata.airport === "LFPG" && graph.metadata.schemaVersion === 1, "Invalid graph metadata");
  const nodes = index(graph.nodes, "node");
  const edges = index(graph.edges, "edge");
  const locations = index(graph.locations, "location");
  const stands = new Set(graph.locations.filter(i => i.kind === "stand").map(i => i.id));
  const runways = new Set(graph.locations.filter(i => i.kind === "runway").map(i => i.name));
  const counts = graph.metadata.counts;
  assert(nodes.size && edges.size && nodes.size === counts.nodes && edges.size === counts.edges &&
    stands.size === counts.stands && runways.size === counts.runwayEnds, "Graph counts disagree with metadata");
  for (const node of graph.nodes)
    assert([node.x, node.y, node.lat, node.lon].every(Number.isFinite), "Invalid coordinates " + node.id);
  for (const edge of graph.edges) {
    references([edge.from, edge.to], nodes, edge.id);
    assert(Number.isFinite(edge.length) && edge.length > 0, "Invalid length " + edge.id);
  }
  for (const loc of graph.locations)
    if (loc.nodeId != null) references([loc.nodeId], nodes, loc.id);

  const flags = index(aircraft.airportFlags, "airport flag");
  assert(flags.size === 2 && flags.has("colored-dual-axis") && flags.has("southwest-deicing-occupied") &&
    [...flags.values()].every(item => item.default === false), "Unsupported airport flags or defaults");
  for (const rule of [...aircraft.edgeRules, ...aircraft.turnRules]) {
    const condition = rule.condition;
    if (condition === undefined) continue;
    assert(condition && typeof condition === "object" && !Array.isArray(condition) &&
      Object.keys(condition).every(key => ["typeCodes", "excludedTypeCodes", "wingspanMetres", "airportFlags"].includes(key)),
      "Unsupported aircraft restriction " + rule.id);
    if ("airportFlags" in condition) references(condition.airportFlags, flags, rule.id);
    if ("wingspanMetres" in condition) {
      const limits = condition.wingspanMetres;
      assert(limits && typeof limits === "object" && !Array.isArray(limits) && Object.entries(limits).every(
        ([key, value]) => ["gt", "gte", "lt", "lte"].includes(key) && Number.isFinite(value)), "Invalid wingspan " + rule.id);
    }
  }
  const axes = index(corridors.axes, "axis");
  const zones = index(corridors.zones, "zone");
  assert(axes.size && axes.size <= 63 && zones.size && zones.size <= 31, "Invalid native routing bitmask size");
  for (const doc of [ops, corridors, aircraft]) {
    assert(doc.edgeRules?.length, "Missing edge rules");
    references(Object.keys(doc.edgeNameOverrides || {}), edges, "edgeNameOverrides");
    for (const field of ["edgeRules", "turnRules", "clearanceRules", "priorityRules", "advisories",
      "axes", "zones", "specialAreas", "flowPolicies"]) {
      if (!doc[field]) continue;
      for (const [id, rule] of index(doc[field], field)) {
        for (const key of ["edgeIds", "portalEdgeIds", "priorityFromEdgeIds", "originPortalEdgeIds", "destinationPortalEdgeIds"])
          if (rule[key]) references(rule[key], edges, id);
        for (const key of ["portalNodeIds", "destinationNodeIds"]) if (rule[key]) references(rule[key], nodes, id);
        for (const key of ["originZoneIds", "destinationZoneIds"]) if (rule[key]) references(rule[key], zones, id);
        for (const key of ["preferredAxisIds", "firstMainAxisIds", "lastMainAxisIds"])
          if (rule[key]) references(rule[key], axes, id);
        for (const group of rule.requiredAxisGroups || []) references(group, axes, id);
        if (rule.standIds) references(rule.standIds, stands, id);
        if (field === "edgeRules") assert(rule.edgeIds?.length, "Empty edge rule " + id);
        if (field === "turnRules") assert(rule.viaNodeId && rule.fromEdgeId && rule.toEdgeId, "Incomplete turn " + id);
        const node = rule.viaNodeId || rule.nodeId;
        if (node) references([node], nodes, id);
        for (const link of [rule.fromEdgeId, rule.toEdgeId]) if (link) {
          const edge = edges.get(link);
          assert(edge && (!node || edge.from === node || edge.to === node), id + " invalid adjacent edge " + link);
        }
      }
    }
  }
  const labels = new Map(graph.labels.filter(i => i.kind === "stand").map(i => [i.name, i]));
  for (const [label, binding] of index(ops.standBindings || [], "stand binding", "label")) {
    const node = nodes.get(binding.nodeId);
    const links = graph.edges.filter(edge => edge.from === binding.nodeId || edge.to === binding.nodeId);
    assert(node && labels.has(label) && distance(labels.get(label), node) <= 20 &&
      links.length === (binding.junction ? 2 : 1) &&
      links.every(i => i.kind === "parking_position" && i.name === binding.spur), "Invalid stand binding " + label);
  }
  return { nodes, locations, runways };
}

function checkAccess(ops, { nodes, locations, runways }) {
  const points = index(ops.operationalLocations, "operational location");
  const access = index(ops.runwayAccess, "runway access", "locationId");
  assert(access.size > 0 && access.size === points.size, "Unpaired runway access");
  for (const flow of ["east", "west"]) for (const role of ["arrival", "departure"]) {
    const active = ops.runwayUse[flow][role];
    references(active, runways, flow + "/" + role);
    for (const runway of active)
      assert(ops.runwayAccess.some(i => i.configuration === flow && i.role === role && i.runway === runway),
        "Missing runway access " + runway);
  }
  for (const [id, entry] of access) {
    const point = points.get(id);
    assert(point && ["runway", "configuration", "role", "connector"].every(k => point[k] === entry[k]) &&
      id === ["operation", entry.role, entry.runway, entry.connector].join(":"), "Access metadata mismatch " + id);
    assert(runways.has(entry.runway) && ops.runwayUse[entry.configuration]?.[entry.role]?.includes(entry.runway),
      "Wrong runway or flow " + id);
    const hold = locations.get(point.sourceHoldingLocationId);
    assert(nodes.has(point.nodeId) && hold?.kind === "holding_point" && hold.nodeId === point.nodeId,
      "Invalid holding point reference " + id);
  }
}

function checkCatalog(ops, catalog) {
  const supported = new Map(ops.runwayAccess.filter(i => i.role === "departure")
    .map(i => [i.runway + "/" + i.connector, i]));
  const standard = catalog.smart_ground_preferences;
  assert(standard && Object.keys(standard).length, "Missing LFPG standard holding points");
  for (const [runway, prefs] of Object.entries(standard)) {
    for (const [wake, name] of Object.entries(prefs)) {
      const access = supported.get(runway + "/" + name);
      assert(/^[LMHJ]$/.test(wake) && catalog[runway]?.includes(name) && access && !access.pprRequired,
        "Invalid automatic HP " + runway + "/" + wake + "/" + name);
    }
  }
  const manual = new Set(Object.entries(catalog).filter(([, values]) => Array.isArray(values))
    .flatMap(([runway, values]) => values.map(name => runway + "/" + name)));
  const onlyManual = [...manual].filter(id => !supported.has(id));
  const onlyGraph = [...supported.keys()].filter(id => !manual.has(id));
  return "manual only " + onlyManual.length + " [" + onlyManual.slice(0, 12).join(", ") + "], graph only " +
    onlyGraph.length + " [" + summary(onlyGraph) + "]";
}

function avisoLabels(aviso, ops) {
  assert(aviso.type === "FeatureCollection" && aviso.metadata?.airport === "LFPG", "Expected an LFPG AVISO");
  const labels = new Map();
  for (const feature of aviso.features) {
    const p = feature.properties || {};
    if (p.airport) assert(p.airport === "LFPG", "Mixed airport IDs in AVISO");
    if (feature.geometry?.type !== "Point") continue;
    const groups = p.vsmr_group_ids || [];
    const kind = groups.includes("labels-runways") ? "runway" : groups.includes("labels-holding-points") ? "hp" :
      p.style_id === "label.gates" ? "stand" : p.style_id === "label.taxiways" ? "taxiway" : "";
    if (!kind) continue;
    const name = (p["text-field"] || p.name || "").trim().toUpperCase();
    const [lon, lat] = feature.geometry.coordinates;
    assert(name && Number.isFinite(lon) && Number.isFinite(lat), "Invalid AVISO label " + feature.id);
    // A single real-world label often has distinct Real and Light/Dark features.
    const key = [kind, name, lon, lat].join("|");
    if (!labels.has(key)) labels.set(key, { name, kind, lon, lat });
  }
  const result = [...labels.values()];
  // Give operational connectors labelled as ordinary taxiways the same
  // cross-cycle protection as dedicated HP labels, including Q4 and T10.
  for (const point of ops.operationalLocations)
    for (const label of result)
      if (label.kind === "taxiway" && label.name === point.connector && distance(label, point) <= 120)
        label.operational = true;
  return result;
}

function nearest(label, pool) {
  let best = Infinity;
  const name = label.name.toUpperCase();
  for (const other of pool) if (other.name === name) best = Math.min(best, distance(label, other));
  return best;
}

function checkLayout({ graph, operations: ops }, labels, runwayIds) {
  const runway = labels.filter(i => i.kind === "runway");
  const surface = labels.filter(i => i.kind !== "stand");
  for (const name of runwayIds) {
    const expected = graph.labels.find(i => i.kind === "taxiway" && i.name === name);
    assert(expected && nearest(expected, runway) <= 75, "Missing or shifted runway label " + name);
  }
  for (const point of ops.operationalLocations) {
    // Some connectors (Q4, T10 and R1) use ordinary taxiway labels. Match
    // the nearest occurrence, never an identically named gate or terminal.
    const gap = nearest({ ...point, name: point.connector }, surface);
    assert(gap <= 120, "Missing or shifted operational label " + point.runway + "/" + point.connector);
  }
  // The graph retains a handful of old taxiway anchors. Flag bulk movement
  // without failing the AIRAC for small editorial offsets in those labels.
  const anchors = graph.labels.filter(i => i.kind === "taxiway");
  const drift = anchors.filter(i => nearest(i, surface) > 75);
  assert(anchors.length && drift.length <= anchors.length * 0.05, "Substantial graph/AVISO label drift " +
    drift.length + " of " + anchors.length + " [" + summary(drift.map(i => i.name)) + "]");
  // Informational only: native stand resolution also checks aliases, reviewed
  // bindings, parking connectivity and reachability.
  const graphStands = new Set(graph.locations.filter(i => i.kind === "stand" && i.nodeId).map(i => i.name));
  const gates = new Set(labels.filter(i => i.kind === "stand").map(i => i.name));
  const direct = [...gates].filter(name => graphStands.has(name)).length;
  return "graph label drift " + drift.length + "/" + anchors.length + ", direct stand IDs " + direct + "/" + gates.size;
}

function compareCycle(current, next) {
  const changes = [];
  let critical = 0;
  for (const label of current) {
    const { name, kind } = label;
    const group = next.filter(i => i.kind === kind);
    const metres = nearest(label, group);
    if (metres <= (kind === "hp" || label.operational ? 45 : 75)) continue;
    const renamed = !Number.isFinite(metres) && group.find(i => distance(i, label) < 12);
    const issue = renamed ? name + " renamed to " + renamed.name :
      Number.isFinite(metres) ? name + " shifted " + Math.round(metres) + "m" : name + " missing";
    changes.push({ kind, issue });
    if (kind === "hp" || kind === "runway" || label.operational) ++critical;
  }
  const operational = changes.filter(i => i.kind !== "stand");
  const baseline = current.filter(i => i.kind !== "stand");
  const additions = next.filter(i => i.kind !== "stand" && nearest(i, baseline) > 75);
  const total = operational.length + additions.length;
  const stands = current.filter(i => i.kind === "stand");
  const standChanges = changes.filter(i => i.kind === "stand").map(i => i.issue);
  for (const stand of next)
    if (stand.kind === "stand" && nearest(stand, stands) > 75) standChanges.push(stand.name + " added");
  const report = "changed/missing " + operational.length + ", new " + additions.length +
    " [" + summary(operational.map(i => i.issue)) + "], stand changes " + standChanges.length + " [" + summary(standChanges) + "]";
  assert(!critical && total <= baseline.length * 0.05 && standChanges.length <= Math.max(1, stands.length * 0.05),
    "AIRAC mismatch: " + report);
  return report;
}

function negativeTests(bundle, refs) {
  const ops = bundle.operations;
  const graph = bundle.graph;
  const sample = '{"example":1}\n';
  verifyDigest(sample.replace("\n", "\r\n"), digest(sample), "fixture");
  assert.throws(() => verifyDigest(sample + " ", digest(sample), "fixture"), /SHA-256 mismatch/);
  parity({ a: { x: 1, y: 2 } }, { a: { y: 2, x: 1 } });
  assert.throws(() => parity(bundle, { ...bundle, corridors: {} }), /content differs/);
  assert.throws(() => checkGraph({ ...bundle, graph: { ...graph, metadata: { airport: "XXXX" } } }), /metadata/);
  const bad = { ...ops.edgeRules[0], edgeIds: ["missing"] };
  assert.throws(() => checkGraph({ ...bundle, operations: { ...ops, edgeRules: [bad] } }), /unknown reference/);
  const badAccess = ops.runwayAccess.map((i, index) => index ? i : { ...i, runway: "00" });
  assert.throws(() => checkAccess({ ...ops, runwayAccess: badAccess }, refs), /[Aa]ccess/);
  const pprOnly = { runwayAccess: [{ role: "departure", runway: "08L", connector: "T1", pprRequired: true }] };
  assert.throws(() => checkCatalog(pprOnly, { "08L": ["T1"], smart_ground_preferences: {
    "08L": { M: "T1" }
  } }), /Invalid automatic HP/);
  const hp = { name: "D3", kind: "hp", lat: 49, lon: 2.5 };
  const labels = [hp, { ...hp, kind: "taxiway", name: "A" }, { ...hp, kind: "stand", name: "A01" }];
  assert.throws(() => compareCycle(labels, labels.filter(i => i !== hp)), /D3 missing/);
  assert.throws(() => compareCycle(labels, labels.map(i => i === hp ? { ...i, name: "NEW" } : i)), /renamed to NEW/);
  assert.throws(() => compareCycle(labels, labels.map(i => i === hp ? { ...i, lat: i.lat + 0.001 } : i)), /shifted/);
  assert.throws(() => compareCycle(labels, labels.filter(i => i.kind !== "taxiway")), /AIRAC mismatch/);
  compareCycle(labels, labels.filter(i => i.kind !== "stand"));
  assert.throws(() => compareCycle([...labels, { ...labels[2], name: "A02" }], labels.slice(0, 2)), /stand changes 2/);
}

function main(args) {
  assert(!args.length || (args.length === 2 && args[0] === "--aviso"), "Usage: node test-smart-ground-airac.js [--aviso file]");
  const native = loadBundle(path.join(data, "SmartGround"), "_");
  const web = loadBundle(path.join(__dirname, "../../smart-ground/public/data"), "-");
  parity(native, web);
  const refs = checkGraph(native);
  checkAccess(native.operations, refs);
  const catalog = read(path.join(data, "holding_points.json")).LFPG;
  const manual = checkCatalog(native.operations, catalog);
  const labels = avisoLabels(read(path.join(data, "AVISO/LFPG.geojson")), native.operations);
  const status = checkLayout(native, labels, refs.runways);
  negativeTests(native, refs);
  console.log("Smart Ground LFPG: 4 paired datasets, " + native.operations.runwayAccess.length +
    " accesses, " + status + ". HP " + manual);
  if (args.length) {
    const candidate = avisoLabels(read(args[1]), native.operations);
    const changes = compareCycle(labels, candidate);
    console.log("Next AVISO: " + checkLayout(native, candidate, refs.runways) + ". " + changes);
  }
}

try {
  main(process.argv.slice(2));
} catch (error) {
  console.error("Smart Ground AIRAC check failed: " + error.message);
  process.exitCode = 1;
}
