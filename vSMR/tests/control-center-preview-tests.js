async function runPreviewTests(api, expect, { initial, outbound, waitFor }) {
  const find = selector => document.querySelector(selector);
  const fixture = structuredClone(initial);
  fixture.reason = "reload";
  const profile = fixture.profiles.find(item => item.name);
  fixture.activeProfile = profile.name;
  fixture.recoveryConfirmed = true;
  const first = { name: "First <img id=unsafePreview>", stop_processing: true, detail: "normal",
    when: { field: "cdm.tobt", op: "set" }, effects: [{ type: "field_bold", field: "callsign", value: true }] };
  profile.rules = { version: 2, items: [first, { ...first, name: "Second", stop_processing: false, detail: "any" }] };
  api.receive({ version: 1, id: "preview-start", type: "state.authoritative", payload: fixture });
  api.open("display");
  const latest = () => outbound.filter(item => item.type === "preview.rules").at(-1);
  const reply = (request, text) => api.receive({ version: 1, id: request.id, type: "preview.result", payload: {
    matches: [0, 1], normal: { lines: [[{ text, bold: true }]] }, detailed: { lines: [[{ text: "Detailed" }]] }
  } });
  let before = latest();
  find('[data-profile-tab="tags"]').click();
  if (!await waitFor(() => latest() !== before, "Tags requests a native preview")) return;
  const sgTokens = find('#tagTokenSelect optgroup[label="Smart Ground"]');
  expect(sgTokens && ["sg_route", "sg_next", "sg_stop", "sg_hp", "sg_distance", "sg_eta", "sg_status", "sg_conflict"]
    .every(token => sgTokens.querySelector(`option[value="${token}"]`)?.textContent.length > token.length),
    "The tag editor lists Smart Ground tokens with explanatory labels");
  const tag = latest();
  reply(tag, "<img id=unsafeTag>");
  expect(find("#tagPreviewNormal").textContent === "<img id=unsafeTag>" && !find("#unsafeTag") &&
    find("#tagPreviewDetailed").textContent === "Detailed", "Tag preview safely shows both native variants");
  find('[data-profile-tab="rules"]').click();
  const baseline = JSON.stringify(api.getState().profiles);
  const start = outbound.length;
  const panel = find("#ruleSimulator");
  panel.open = true;
  try {
    if (!await waitFor(() => latest() !== tag, "Opening simulator requests a sample")) return;
    const original = latest();
    const offset = find('[data-sample="tobt"]');
    offset.value = "-5";
    offset.dispatchEvent(new Event("input", { bubbles: true }));
    offset.dispatchEvent(new Event("change", { bubbles: true }));
    if (!await waitFor(() => latest() !== original, "Editing a sample posts an updated preview")) return;
    const updated = latest();
    expect(updated.payload.sample.tobt === -5 && updated.payload.rules.length === 2, "Native simulator receives numeric offsets and ordered rules");
    reply(updated, "Current");
    reply(original, "Stale");
    expect(find("#simulationPreview").textContent === "Current" && !find("#unsafePreview") &&
      find("#simulationTrace").textContent.includes("Skipped"), "Simulation ignores old responses and respects stop processing");
    before = latest();
    find("#simulationDetail").value = "detailed";
    find("#simulationDetail").dispatchEvent(new Event("change", { bubbles: true }));
    if (!await waitFor(() => latest() !== before, "Detail change refreshes the sample")) return;
    reply(latest(), "Normal");
    expect(find("#simulationPreview").textContent === "Detailed" && find("#simulationTrace li:last-child").classList.contains("applied-rule"),
      "Detailed sample skips normal-only tag effects");
    expect(JSON.stringify(api.getState().profiles) === baseline && !outbound.slice(start).some(item => item.type === "state.save"),
      "Testing rules never edits or saves the real profile");
  } finally {
    panel.open = false;
    find("#simulationDetail").value = "normal";
    find("#simulationReset").click();
    find('[data-profile-tab="colors"]').click();
  }
}
