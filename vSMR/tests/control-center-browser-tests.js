"use strict";

(async function runControlCenterBrowserTests() {
  const result = document.createElement("pre");
  result.id = "vsmr-browser-test-result";
  result.dataset.status = "running";
  document.body.append(result);

  const failures = [];
  const expect = (condition, message) => {
    if (!condition) failures.push(message);
  };
  const waitFor = async (predicate, message, timeoutMs = 2500) => {
    const deadline = performance.now() + timeoutMs;
    while (performance.now() < deadline) {
      if (predicate()) return true;
      await new Promise(resolve => setTimeout(resolve, 20));
    }
    failures.push(message);
    return false;
  };
  const pressKey = (element, key) => element?.dispatchEvent(new KeyboardEvent("keydown", {
    key,
    bubbles: true,
    cancelable: true
  }));
  const sharedListSamples = [];
  const formControlSamples = [];
  const panelSamples = [];
  const sampledFormControls = new Set();
  const sampledPanels = new Set();
  const isVisible = element => {
    const rect = element.getBoundingClientRect();
    return rect.width > 0 && rect.height > 0;
  };
  const sampleVisiblePrimitives = () => {
    document.querySelectorAll(
      'input:is([type="text"], [type="search"], [type="number"]):not(:disabled), select:not(:disabled)'
    ).forEach(control => {
      if (sampledFormControls.has(control) || !isVisible(control)) return;
      sampledFormControls.add(control);
      const baseStyle = getComputedStyle(control);
      const baseBorderColor = baseStyle.borderTopColor;
      control.focus({ preventScroll: true });
      const focusStyle = getComputedStyle(control);
      formControlSamples.push({
        id: control.id,
        kind: control.matches("select") ? "select" : control.type,
        height: control.getBoundingClientRect().height,
        radius: Number.parseFloat(focusStyle.borderTopLeftRadius),
        baseBorderColor,
        focusBorderColor: focusStyle.borderTopColor,
        focusBoxShadow: focusStyle.boxShadow
      });
    });

    document.querySelectorAll(".panel").forEach(panel => {
      if (sampledPanels.has(panel) || !isVisible(panel)) return;
      sampledPanels.add(panel);
      const style = getComputedStyle(panel);
      const title = panel.querySelector(":scope > .panel-title");
      panelSamples.push({
        signature: [
          style.borderTopWidth,
          style.borderTopStyle,
          style.borderTopColor,
          style.borderTopLeftRadius,
          style.backgroundColor
        ].join("|"),
        titleHeight: title && isVisible(title) ? title.getBoundingClientRect().height : null
      });
    });
  };
  const sampleSharedList = (selector, label) => {
    const list = document.querySelector(selector);
    expect(Boolean(list), `${label} list is rendered`);
    expect(list?.classList.contains("ui-list"),
      `${label} uses the shared list component`);
    const rows = Array.from(list?.querySelectorAll(".ui-list__row") || []);
    expect(rows.length > 0, `${label} renders shared list rows`);
    expect(rows.every(row =>
      (row.getAttribute("role") === "option" && (row.matches("button") || row.tabIndex >= 0)) ||
      (row.getAttribute("role") === "listitem" &&
        Boolean(row.querySelector(":scope > .ui-list__selection")))),
      `${label} rows use a shared selectable-row structure`);
    const visibleRow = rows.find(row => row.getBoundingClientRect().height > 0);
    expect(Boolean(visibleRow), `${label} has a measurable visible row`);
    if (!list || !visibleRow) return rows;

    const listStyle = getComputedStyle(list);
    const rowStyle = getComputedStyle(visibleRow);
    expect(listStyle.overflowY === "auto" || listStyle.overflowY === "scroll",
      `${label} uses the shared scrolling behavior`);
    sharedListSamples.push({
      label,
      listWidth: list.getBoundingClientRect().width,
      rowHeight: visibleRow.getBoundingClientRect().height,
      rowSignature: [
        rowStyle.paddingTop,
        rowStyle.paddingRight,
        rowStyle.paddingBottom,
        rowStyle.paddingLeft,
        rowStyle.fontFamily,
        rowStyle.fontSize,
        rowStyle.lineHeight,
        rowStyle.borderRadius
      ].join("|")
    });
    return rows;
  };

  try {
    const api = window.vsmrControlCenter;
    expect(Boolean(api), "supported Control Center API is published");
    expect(typeof api?.receive === "function", "host receive API is available");
    expect(typeof api?.getState === "function", "state snapshot API is available");

    const initial = api.getState();
    expect(Array.isArray(initial.profiles) && initial.profiles.length > 0,
      "bundled profiles initialize");
    expect(initial.aviso?.type === "FeatureCollection", "bundled AVISO initializes");
    expect(initial.settings?.avisoColorPalette === "light" && initial.aviso?.metadata?.default_color_palette === "light",
      "new AVISO sessions and the bundled preview default to Light");

    const authoritative = structuredClone(initial);
    authoritative.airport = "TEST";
    authoritative.activeProfile = authoritative.profiles[0]?.name || "Default";
    authoritative.recoveryConfirmed = true;
    authoritative.settings ||= {};
    authoritative.settings.dataHealth = {
      ...(authoritative.settings.dataHealth || {}),
      profilesHealthy: true,
      avisoHealthy: true
    };
    const hostileProfileName = 'Profile <img id="vsmr-profile-injection" src=x>';
    const hostileGroupName = 'Group <img id="vsmr-group-injection" src=x>';
    if (authoritative.profiles[0]) {
      authoritative.profiles[0].name = hostileProfileName;
      authoritative.profiles[0].rules = { version: 1, items: [] };
    }
    authoritative.activeProfile = hostileProfileName;
    const authoritativeMetadata = authoritative.profiles.find(entry => entry?._vsmr)?._vsmr;
    if (authoritativeMetadata) {
      authoritativeMetadata.aviso_presets = {
        airports: { KEPT: { items: [], default: "" } }
      };
    }
    authoritative.profiles.forEach(profile => { if (profile?.name) delete profile.aviso_presets; });
    authoritative.aviso.vsmr_groups = [{
      id: "browser-hostile-group",
      name: hostileGroupName,
      visible: true,
      accent: "#84b7d5"
    }];
    api.receive({
      version: 1,
      id: "browser-state-1",
      type: "state.authoritative",
      payload: authoritative
    });
    expect(api.getState().airport === "TEST", "native authoritative state is applied");
    const presetMetadataAfterRead = api.getState().profiles.find(entry => entry?._vsmr)?._vsmr;
    expect(!Object.hasOwn(presetMetadataAfterRead?.aviso_presets?.airports || {}, "TEST"),
      "opening an airport does not manufacture a persisted empty preset override");
    expect(Array.isArray(presetMetadataAfterRead?.aviso_presets?.airports?.KEPT?.items) &&
      presetMetadataAfterRead.aviso_presets.airports.KEPT.items.length === 0,
      "an explicit saved empty preset array remains intact");
    const contentSecurityPolicy = document.querySelector(
      'meta[http-equiv="Content-Security-Policy"]')?.content || "";
    expect(contentSecurityPolicy.includes("default-src 'none'") &&
      contentSecurityPolicy.includes("script-src 'self'") &&
      contentSecurityPolicy.includes("style-src 'self' 'unsafe-inline'") &&
      contentSecurityPolicy.includes("img-src 'self' data: https://icons.vsmr") &&
      contentSecurityPolicy.includes("connect-src 'none'"),
      "Control Center policy permits only its self-hosted UI, inline style variables and mapped icon host");

    const displayButton = document.querySelector('.rail-button[data-page="display"]');
    displayButton?.click();
    expect(displayButton?.classList.contains("active"), "page navigation event is bound");
    expect(document.querySelector("#closeButton")?.textContent.trim() === "X",
      "Control Center and native inset close buttons use the same X glyph");
    displayButton?.blur();
    displayButton?.dispatchEvent(new FocusEvent("focusin", { bubbles: true }));
    await waitFor(() => {
      const tooltip = document.querySelector("#interactionTooltip.visible");
      return tooltip && /display page/i.test(tooltip.textContent);
    }, "interactive controls expose a delayed explanatory tooltip", 1200);
    expect(Boolean(displayButton?.querySelector("svg rect")),
      "Display navigation uses a recognizable monitor icon");

    const outbound = [];
    window.addEventListener("vsmr-control-center", event => outbound.push(event.detail));

    const rulesTab = document.querySelector('[data-profile-tab="rules"]');
    rulesTab?.click();
    const emptyRuleEditor = document.querySelector("#ruleEditorEmpty");
    const ruleEditorForm = document.querySelector("#ruleEditorForm");
    const templateGroup = ruleEditorForm?.querySelector(".rule-templates-group");
    const conditionsGroup = ruleEditorForm?.querySelector(".conditions-group");
    const effectsGroup = ruleEditorForm?.querySelector(".output-group");
    expect(Boolean(templateGroup && conditionsGroup && effectsGroup) &&
      Boolean(templateGroup.compareDocumentPosition(conditionsGroup) & Node.DOCUMENT_POSITION_FOLLOWING) &&
      Boolean(conditionsGroup.compareDocumentPosition(effectsGroup) & Node.DOCUMENT_POSITION_FOLLOWING),
      "Rules place a separate Templates section before Conditions and Effects");
    expect(!document.querySelector(".rule-order-help") &&
      !templateGroup?.querySelector(".rule-help") && !effectsGroup?.querySelector(".rule-help"),
      "Rules omit the redundant explanatory paragraphs");
    expect(Boolean(effectsGroup?.querySelector('legend [data-action="add-rule-effect"]')),
      "Add effect is available in the Effects heading");
    const ruleNameWithoutSelection = document.querySelector("#ruleName");
    expect(Boolean(emptyRuleEditor) && !emptyRuleEditor.hidden && Boolean(ruleEditorForm?.hidden),
      "an empty rules list shows a dedicated non-editable state");
    expect(Array.from(ruleEditorForm?.querySelectorAll("input, select, button") || [])
      .every(control => control.disabled),
      "rule controls stay disabled until a rule exists");
    if (ruleNameWithoutSelection) {
      ruleNameWithoutSelection.value = "must not stage";
      ruleNameWithoutSelection.dispatchEvent(new Event("input", { bubbles: true }));
    }
    const colorsAfterEmptyEdit = document.querySelector('[data-profile-tab="colors"]');
    colorsAfterEmptyEdit?.click();
    expect(colorsAfterEmptyEdit?.getAttribute("aria-selected") === "true",
      "editing cannot trap navigation when no rule exists");
    rulesTab?.click();
    document.querySelector('#ruleEditorEmpty [data-action="new-rule"]')?.click();
    const ruleProfile = () => api.getState().profiles.find(profile => profile?.name === hostileProfileName);
    const currentRule = () => ruleProfile()?.rules?.items[Number(document.querySelector('#ruleList [aria-selected="true"]')?.dataset.ruleIndex || 0)];
    const changeRuleControl = (selector, value, eventType = "change") => {
      const control = document.querySelector(selector);
      expect(Boolean(control), `Rule control exists: ${selector}`);
      if (!control) return;
      if (control.type === "checkbox") control.checked = Boolean(value); else control.value = value;
      control.dispatchEvent(new Event(eventType, { bubbles: true }));
    };
    const rootGroupAction = action => document.querySelector(`#criteriaList > .rule-condition-group > .rule-group-tools [data-action="${action}"]`)?.click();
    const template = name => { document.querySelector("#ruleTemplate").value = name; document.querySelector('[data-action="apply-rule-template"]')?.click(); };
    expect(!document.querySelector("#ruleName")?.disabled && !ruleEditorForm?.hidden &&
      document.querySelectorAll("#criteriaList .criterion-row").length === 1, "creating a rule enables a complete condition editor");
    expect(!document.querySelector("#ruleTagType") && currentRule()?.tag_type === "any" &&
      document.querySelector("#ruleLegacyTagScope")?.hidden,
      "new rules use Status without a separate Tag selector or hidden tag restriction");
    expect(ruleProfile()?.rules?.version === 2 && document.querySelectorAll(".rule-editor-summary-grid > fieldset").length === 2 &&
      document.querySelectorAll("#ruleEffectsList .rule-effect-row").length === 1, "new rules use v2 condition trees and an effects list");
    expect(document.querySelector("#ruleConditionCount")?.textContent === "1" &&
      document.querySelector("#ruleEffectCount")?.textContent === "1",
      "Rules headings show current condition and effect counts");
    const availableRuleFields = Array.from(document.querySelectorAll('#criteriaList [data-field="field"] option')).map(option => option.value);
    expect(["cdm.tobt", "cdm.tobt_state", "flight.sid", "flight.deprwy", "flight.scratchpad", "flight.holdingpoint", "vsid.sid", "vsid.rwy", "vsid.cfl"]
      .every(field => availableRuleFields.includes(field)), "Rules expose CDM offsets, flight fields and vSID data");
    changeRuleControl("#ruleName", "Browser rule", "input");
    await waitFor(() => outbound.some(message => message.type === "state.save" &&
      JSON.stringify(message.payload?.profiles || []).includes("Browser rule")), "new v2 rules can be edited and saved");
    template("tobt");
    expect(currentRule()?.when?.all?.[0]?.min === -5 && currentRule()?.when?.all?.[0]?.max === 5, "TOBT template uses signed -5 to +5 minute bounds");
    changeRuleControl('#criteriaList [data-field="min"]', 6, "input");
    expect(currentRule()?.when?.all?.[0]?.min === -5 && !document.querySelector("#ruleValidationMessage")?.hidden, "an inverted range preserves the last valid rule");
    changeRuleControl('#criteriaList [data-field="min"]', -4, "input");
    expect(currentRule()?.when?.all?.[0]?.min === -4 && document.querySelector("#ruleValidationMessage")?.hidden, "repairing a numeric draft saves without repainting the input");
    template("sid-runway");
    expect(currentRule()?.when?.all?.[0]?.field === "flight.sid" && currentRule()?.when?.all?.[1]?.field === "flight.deprwy", "SID/runway templates combine independent lists");
    expect(document.querySelector("#ruleConditionCount")?.textContent === "2",
      "applying a template updates the condition count");
    changeRuleControl('#criteriaList .criterion-row:nth-child(1) [data-field="values"]', "OPALE6B, LGL7A", "input");
    expect(currentRule()?.when?.all?.[0]?.values?.join(",") === "OPALE6B,LGL7A", "SID lists persist as structured values");
    changeRuleControl('#criteriaList .criterion-row:nth-child(1) [data-field="values"]', "", "input");
    expect(currentRule()?.when?.all?.[0]?.values?.length === 2 && !document.querySelector("#ruleValidationMessage")?.hidden, "empty lists cannot broaden a saved rule");
    changeRuleControl('#criteriaList .criterion-row:nth-child(1) [data-field="values"]', "OPALE6B, LGL7A", "input");
    rootGroupAction("add-condition-group");
    changeRuleControl('#criteriaList .rule-condition-group[data-node-path="/all/2"] > .rule-group-tools [data-field="group"]', "not");
    rootGroupAction("add-condition-group");
    changeRuleControl('#criteriaList .criterion-row[data-node-path="/all/3/any/0"] [data-field="field"]', "flight.scratchpad");
    changeRuleControl('#criteriaList .criterion-row[data-node-path="/all/3/any/0"] [data-field="op"]', "equals");
    changeRuleControl('#criteriaList .criterion-row[data-node-path="/all/3/any/0"] [data-field="value"]', "READY", "input");
    expect(Boolean(currentRule()?.when?.all?.[2]?.not) && currentRule()?.when?.all?.[3]?.any?.[0]?.value === "READY", "nested ALL/ANY/NOT groups retain exact scratchpad conditions");
    rootGroupAction("add-condition");
    changeRuleControl('#criteriaList .criterion-row[data-node-path="/all/4"] [data-field="field"]', "flight.holdingpoint");
    changeRuleControl('#criteriaList .criterion-row[data-node-path="/all/4"] [data-field="op"]', "equals");
    changeRuleControl('#criteriaList .criterion-row[data-node-path="/all/4"] [data-field="value"]', "N4", "input");
    expect(currentRule()?.when?.all?.[4]?.value === "N4", "holding-point and runway conditions combine in one tree");
    document.querySelector('[data-action="add-rule-effect"]')?.click();
    changeRuleControl('#ruleEffectsList [data-effect-index="1"] [data-field="effect-type"]', "field_color");
    changeRuleControl('#ruleEffectsList [data-effect-index="1"] [data-field="effect-field"]', "scratchpad");
    changeRuleControl('#ruleEffectsList [data-effect-index="1"] [data-field="effect-color"]', "#00FF00", "input");
    changeRuleControl('#ruleEffectsList [data-effect-index="1"] [data-field="effect-alpha"]', 128, "input");
    document.querySelector('[data-action="add-rule-effect"]')?.click();
    changeRuleControl('#ruleEffectsList [data-effect-index="2"] [data-field="effect-type"]', "field_blink");
    changeRuleControl('#ruleEffectsList [data-effect-index="2"] [data-field="effect-field"]', "holdingpoint");
    document.querySelector('[data-action="add-rule-effect"]')?.click();
    changeRuleControl('#ruleEffectsList [data-effect-index="3"] [data-field="effect-type"]', "field_bold");
    changeRuleControl('#ruleEffectsList [data-effect-index="3"] [data-field="effect-value"]', false);
    expect(currentRule()?.effects?.length === 4 && currentRule()?.effects?.[1]?.color?.a === 128 &&
      currentRule()?.effects?.[2]?.value === true && currentRule()?.effects?.[3]?.value === false, "multiple color, opacity, blink and explicit bold-off effects save independently");
    changeRuleControl("#ruleEnabled", false); changeRuleControl("#ruleStopProcessing", true);
    expect(currentRule()?.enabled === false && currentRule()?.stop_processing === true, "enabled and stop-processing options save independently");
    const copiedRule = JSON.stringify(currentRule());
    document.querySelector('[data-action="copy-rule"]')?.click();
    await new Promise(resolve => setTimeout(resolve, 30));
    changeRuleControl("#ruleName", "Temporary rule name", "input");
    document.querySelector('[data-action="paste-rule"]')?.click();
    await waitFor(() => document.querySelector("#ruleName")?.value === "Browser rule", "v2 Rule Copy/Paste restores the rule");
    expect(JSON.stringify(currentRule()) === copiedRule, "copy/paste preserves nested groups, effects and rule flags");
    const clipboardDescriptor = Object.getOwnPropertyDescriptor(navigator, "clipboard");
    let injectedRuleClipboard = "";
    try {
      Object.defineProperty(navigator, "clipboard", { configurable: true, value: { readText: async () => injectedRuleClipboard, writeText: async () => {} } });
      const invalidRules = [
        { ...currentRule(), when: { all: [] } },
        { ...currentRule(), when: { field: "flight.scratchpad", op: "set", value: "extra" } },
        { ...currentRule(), when: { field: "flight.scratchpad", op: "equals", value: "x".repeat(513) } },
        { ...currentRule(), when: { field: "flight.scratchpad", op: "equals", value: "bad\nvalue" } },
        { ...currentRule(), statuses: ["unsupported"] }, { ...currentRule(), enabled: "false" },
        { ...currentRule(), effects: [{ type: "text_color", field: "callsign", color: { r: 0, g: 0, b: 0, a: 255 } }] },
        { ...currentRule(), effects: [{ type: "field_blink", field: "callsign", value: true, color: { r: 0, g: 0, b: 0 } }] }
      ];
      for (const invalid of invalidRules) {
        injectedRuleClipboard = JSON.stringify({ vsmr: "rule", version: 2, rule: invalid });
        document.querySelector('[data-action="paste-rule"]')?.click();
        await new Promise(resolve => setTimeout(resolve, 25));
        expect(JSON.stringify(currentRule()) === copiedRule, "invalid clipboard data cannot replace or broaden the saved rule");
      }
      injectedRuleClipboard = JSON.stringify({ vsmr: "rule", version: 1, rule: { name: "Legacy rule",
        criteria: [{ source: "custom", token: "asid", condition: "in: OPALE*, LGL" }, { source: "vacdm", token: "CDM_TOBT", condition: "future" }],
        tag_type: "departure", status: "nsts", detail: "normal", text_color: { r: 255, g: 0, b: 0 } } });
      document.querySelector('[data-action="paste-rule"]')?.click();
      await waitFor(() => document.querySelector("#ruleName")?.value === "Legacy rule", "legacy clipboard rules migrate into v2");
      expect(currentRule()?.when?.all?.[0]?.condition === "in: OPALE*, LGL" && currentRule()?.when?.all?.[1]?.source === "cdm" &&
        currentRule()?.when?.all?.[1]?.token === "tobt" && currentRule()?.statuses?.join(",") === "default" &&
        currentRule()?.effects?.[0]?.color?.a === 255 && document.querySelectorAll(".rule-legacy-condition").length === 2,
        "legacy aliases migrate without changing prefix/list conditions or original status behavior");
      expect(currentRule()?.tag_type === "departure" &&
        document.querySelector("#ruleLegacyTagScope")?.textContent === "Departure tag" &&
        !document.querySelector("#ruleLegacyTagScope")?.hidden,
        "an older Tag restriction remains visible next to Status without changing its matching scope");
      changeRuleControl("#ruleStatusAll", true);
      expect(currentRule()?.tag_type === "departure", "editing Status preserves an older Tag restriction");
      injectedRuleClipboard = JSON.stringify({ when: { field: "flight.scratchpad", op: "equals", value: "READY" }, effects: [{ type: "field_blink", field: "callsign" }] });
      document.querySelector('[data-action="paste-rule"]')?.click();
      await waitFor(() => currentRule()?.when?.field === "flight.scratchpad", "native-compatible optional v2 defaults are accepted");
      expect(currentRule()?.enabled === true && currentRule()?.stop_processing === false && currentRule()?.effects?.[0]?.value === true, "omitted v2 options use native defaults");
      injectedRuleClipboard = JSON.stringify({ name: "Any status list", statuses: ["any", "taxi"],
        when: { field: "flight.scratchpad", op: "equals", value: "READY" }, effects: [{ type: "field_blink", field: "callsign" }] });
      document.querySelector('[data-action="paste-rule"]')?.click();
      await waitFor(() => currentRule()?.name === "Any status list", "v2 any-containing status lists are imported");
      expect(currentRule()?.statuses?.join(",") === "any" && document.querySelector("#ruleStatusAll")?.checked,
        "an any-containing v2 status list keeps its wildcard scope instead of narrowing to the other status");
      injectedRuleClipboard = JSON.stringify(currentRule());
      document.querySelector('[data-action="copy-rule"]')?.click();
      await new Promise(resolve => setTimeout(resolve, 20));
      document.querySelector('[data-action="paste-rule"]')?.click();
      await new Promise(resolve => setTimeout(resolve, 25));
      expect(currentRule()?.statuses?.join(",") === "any", "wildcard status scope survives rule copy/paste");
      changeRuleControl("#ruleStatusAll", false);
      changeRuleControl('#ruleStatusOptions [data-rule-status="taxi"]', true);
      expect(currentRule()?.statuses?.join(",") === "taxi", "choosing one status retains an ordinary narrow scope");
      changeRuleControl("#ruleStatusAll", true);
      expect(currentRule()?.statuses?.join(",") === "any", "selecting all statuses saves the native wildcard scope");
      injectedRuleClipboard = JSON.stringify({ name: "Legacy any status list", source: "cdm", token: "tobt", condition: "set",
        status: "taxi | any", text_color: { r: 255, g: 255, b: 255 } });
      document.querySelector('[data-action="paste-rule"]')?.click();
      await waitFor(() => currentRule()?.name === "Legacy any status list", "legacy scalar status lists are imported");
      expect(currentRule()?.statuses?.join(",") === "any" && !Object.hasOwn(currentRule() || {}, "status") && document.querySelector("#ruleStatusAll")?.checked,
        "an any-containing legacy scalar list keeps all-status behavior");
      injectedRuleClipboard = JSON.stringify({ when: { field: "flight.scratchpad", op: "equals", value: "READY" },
        effects: [{ type: "field_blink", field: "callsign" }] });
      await new Promise(resolve => setTimeout(resolve, 200));
      const malformedProfiles = structuredClone(api.getState().profiles);
      const malformedRule = { name: "Malformed imported rule", enabled: "false", statuses: ["unsupported"],
        when: { field: "unsupported.field", op: "set" }, effects: { invalid: true }, unknown: "preserve" };
      malformedProfiles.find(profile => profile?.name === hostileProfileName).rules = { version: 2, items: [malformedRule] };
      api.receive({ version: 1, id: "malformed-v2-rule-test", type: "state.authoritative", payload: {
        profiles: malformedProfiles, activeProfile: hostileProfileName, reason: "reload", avisoFollows: false
      } });
      expect(document.querySelector("#ruleName")?.disabled && !document.querySelector("#ruleValidationMessage")?.hidden &&
        JSON.stringify(currentRule()) === JSON.stringify(malformedRule),
        "malformed saved v2 rules show a disabled editor without coercing flags, scopes, fields or effects");
      const savesBeforeInvalidFocus = outbound.filter(message => message.type === "state.save").length;
      changeRuleControl("#ruleName", "Do not silently repair", "input");
      await new Promise(resolve => setTimeout(resolve, 80));
      expect(JSON.stringify(currentRule()) === JSON.stringify(malformedRule) &&
        outbound.filter(message => message.type === "state.save").length === savesBeforeInvalidFocus,
        "focusing or programmatically editing a malformed rule cannot autosave a broader replacement");
      document.querySelector('[data-action="paste-rule"]')?.click();
      await waitFor(() => currentRule()?.when?.field === "flight.scratchpad" && !document.querySelector("#ruleName")?.disabled,
        "an explicit valid paste recovers a malformed saved rule without trapping navigation");
    } finally { if (clipboardDescriptor) Object.defineProperty(navigator, "clipboard", clipboardDescriptor); else delete navigator.clipboard; }
    changeRuleControl("#ruleName", "Browser rule", "input");
    const importedRootLeaf = structuredClone(currentRule()?.when);
    document.querySelector('#criteriaList > .rule-group-tools [data-action="add-condition"]')?.click();
    expect(currentRule()?.when?.all?.length === 2 && JSON.stringify(currentRule()?.when?.all?.[0]) === JSON.stringify(importedRootLeaf),
      "explicitly adding to an imported root leaf wraps it in ALL without changing its original condition");
    document.querySelector('[data-action="duplicate-rule"]')?.click();
    expect(ruleProfile()?.rules?.items?.length === 2 && currentRule()?.name === "Browser rule copy", "v2 rules duplicate without flattening conditions");
    document.querySelector('[data-action="move-rule-up"]')?.click();
    expect(ruleProfile()?.rules?.items?.[0]?.name === "Browser rule copy", "moving a rule up changes evaluation precedence");
    document.querySelector('[data-action="move-rule-down"]')?.click();
    expect(ruleProfile()?.rules?.items?.[1]?.name === "Browser rule copy", "moving a rule down restores chosen precedence");
    await new Promise(resolve => setTimeout(resolve, 100));

    document.querySelector('.rail-button[data-page="profiles"]')?.click();
    expect(!document.querySelector("#vsmr-profile-injection"),
      "profile names are rendered as text rather than markup");
    expect(document.querySelector("#profileList")?.textContent.includes(hostileProfileName),
      "escaped profile names remain readable");
    const profileName = document.querySelector("#profileName");
    expect(Boolean(profileName), "profile editor is rendered");
    if (profileName) {
      profileName.value = `${profileName.value || "Profile"} browser-test`;
      profileName.dispatchEvent(new Event("input", { bubbles: true }));
    }
    await waitFor(
      () => outbound.some(message => message.type === "state.save" &&
        Array.isArray(message.payload?.profiles)),
      "profile edit emits a state.save request"
    );

	const modeSaveStart = outbound.length;
	document.querySelector('.rail-button[data-page="modes"]')?.click();
	const readyRequirement = document.querySelector("#reqReady");
	expect(Boolean(readyRequirement), "Modes expose the Ready requirement");
	if (readyRequirement) {
		readyRequirement.checked = true;
		readyRequirement.dispatchEvent(new Event("change", { bubbles: true }));
	}
	await waitFor(
		() => outbound.slice(modeSaveStart).some(message => message.type === "state.save" &&
			JSON.stringify(message.payload?.profiles || []).includes('"require_ready":true')),
		"Modes persist the Ready requirement"
	);

    await new Promise(resolve => setTimeout(resolve, 100));
    const groupsButton = document.querySelector('.rail-button[data-page="groups"]');
    groupsButton?.click();
    expect(groupsButton?.classList.contains("active"), "AVISO groups page navigation is bound");
    expect(!document.querySelector("#vsmr-group-injection"),
      "AVISO group names are rendered as text rather than markup");
    expect(document.querySelector("#avisoGroupList")?.textContent.includes(hostileGroupName),
      "escaped AVISO group names remain readable");
    const newGroupButton = document.querySelector('[data-action="new-aviso-group"]');
    expect(Boolean(newGroupButton), "AVISO group action is rendered");
    newGroupButton?.click();
    const folderInput = document.querySelector("#avisoGroupFolder");
    expect(Boolean(folderInput), "AVISO groups expose an optional folder");
    folderInput.value = "LVP <test>";
    folderInput.focus();
    folderInput.dispatchEvent(new Event("input", { bubbles: true }));
    folderInput.dispatchEvent(new Event("change", { bubbles: true }));
    folderInput.blur();
    await waitFor(() => api.getState().aviso.vsmr_groups.some(group => group.folder === "LVP <test>"),
      "Folder edits are staged into the AVISO state");

    await waitFor(
      () => outbound.some(message => message.type === "state.save" &&
        message.payload?.aviso?.type === "FeatureCollection"),
      "AVISO edit emits a state.save request"
    );

    // Exercise every shared list while it is visible so computed dimensions
    // catch page-specific overrides as well as markup regressions.
    document.querySelector('[data-action="open-control-center"]')?.click();
    expect(!document.querySelector("#controlWindow")?.classList.contains("hidden"),
      "Control Center opens for component layout coverage");
    displayButton?.click();
    const colorsTab = document.querySelector('[data-profile-tab="colors"]');
    colorsTab?.click();
    sampleSharedList("#colorTree", "Profile colors");
    sampleVisiblePrimitives();
    const colorList = document.querySelector("#colorTree");
    const colorScrollShell = colorList?.closest(".scroll-cue-shell");
    expect(Boolean(colorScrollShell), "shared lists use the edge-fade scroll shell");
    expect(getComputedStyle(colorList).scrollbarWidth === "none",
      "shared lists hide the native scrollbar");
    if (colorScrollShell && colorList) {
      colorScrollShell.style.height = "56px";
      const lowerCue = colorScrollShell.querySelector(".scroll-edge-cue-bottom");
      if (lowerCue) lowerCue.style.transition = "none";
      // ResizeObserver schedules the cue update on the following animation
      // frame. Let that pipeline run before starting the virtual-time timeout.
      await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)));
      await waitFor(() => colorScrollShell.classList.contains("can-scroll-down"),
        "overflowing lists expose the lower scroll cue");
      await waitFor(() => Boolean(lowerCue) && Number.parseFloat(getComputedStyle(lowerCue).opacity) > 0,
        "the lower list fade becomes visible");
      const lowerCueStyle = lowerCue ? getComputedStyle(lowerCue) : null;
      const lowerArrowStyle = lowerCue?.firstElementChild
        ? getComputedStyle(lowerCue.firstElementChild) : null;
      expect(Boolean(lowerCueStyle) && lowerCueStyle.backgroundImage.includes("linear-gradient"),
        "overflowing lists use a visible edge fade instead of a scroll rail");
      expect(Number.parseFloat(lowerArrowStyle?.borderTopWidth || "0") > 0,
        "the lower list fade includes a small direction arrow");
      colorScrollShell.style.height = "";
    }
    const liveColorRows = () => {
	  const list = Array.from(document.querySelectorAll('#colorTree [role="listbox"]'))
		.find(candidate => candidate.querySelectorAll('.ui-list__row[role="option"]').length > 1);
	  return Array.from(list?.querySelectorAll('.ui-list__row[role="option"]') || [])
		.filter(row => row.getBoundingClientRect().height > 0);
	};
    const colorKeyboardRows = liveColorRows();
    if (colorKeyboardRows.length > 1) {
	  colorKeyboardRows[0].click();
	  const rowsAfterFirstSelection = liveColorRows();
	  rowsAfterFirstSelection[1]?.dispatchEvent(new MouseEvent("click", {
		bubbles: true,
		cancelable: true,
		ctrlKey: true
	  }));
	  expect(document.querySelectorAll('#colorTree .ui-list__row[aria-selected="true"]').length === 2 &&
		document.querySelector("#selectedColorPath")?.textContent === "2 colors",
		"Profile colors support additive multi-selection");
	  const multiColorHex = document.querySelector("#colorHex");
	  if (multiColorHex) {
		multiColorHex.value = "#123456";
		multiColorHex.dispatchEvent(new Event("input", { bubbles: true }));
	  }
	  const rowsAfterMultiSelection = liveColorRows();
	  expect(rowsAfterMultiSelection.slice(0, 2).every(row =>
		row.style.getPropertyValue("--node-color") === "#123456"),
		"a profile-color edit applies to every selected color");
      rowsAfterMultiSelection[0].focus();
      pressKey(rowsAfterMultiSelection[0], "ArrowDown");
      expect(document.activeElement === rowsAfterMultiSelection[1],
        "shared list keyboard navigation moves focus to the next row");
    } else {
      expect(false, "Profile colors provide two rows for keyboard navigation coverage");
    }

    colorsTab?.focus();
    pressKey(colorsTab, "ArrowRight");
    const iconsTab = document.querySelector('[data-profile-tab="icons"]');
    expect(document.activeElement === iconsTab && iconsTab?.getAttribute("aria-selected") === "true",
      "shared tabs move focus and selection with ArrowRight");
    expect(colorsTab?.getAttribute("aria-selected") === "false",
      "shared tabs clear the previous ARIA selection");
    expect(Boolean(document.querySelector(".icon-preview-column")) &&
      Boolean(document.querySelector(".icon-settings-stack")),
      "Icons use a dedicated preview column and shared settings cards");
    const symbolScaleRange = document.querySelector("#targetSymbolScale");
    expect(document.querySelector('#targetIconStyle option[value="diamond"]')?.textContent === "Diamond",
      "Diamond icon style is capitalized without changing its stored value");
    expect(symbolScaleRange?.min === "0.25" && symbolScaleRange?.max === "5",
      "target symbol scaling exposes the complete 0.25× to 5.00× range");
    const iconPreviewStage = document.querySelector(".icon-preview-stage");
    const initialIconPreviewBackground = iconPreviewStage
      ? getComputedStyle(iconPreviewStage).backgroundColor
      : "";
    const previewFlight = document.querySelector(".icon-preview-flight");
    const previewTrail = previewFlight?.querySelector(".icon-preview-trail");
    const previewSymbol = previewFlight?.querySelector(".icon-preview-symbol");
    const previewTrailRect = previewTrail?.getBoundingClientRect();
    const previewSymbolRect = previewSymbol?.getBoundingClientRect();
    expect(Boolean(previewFlight) && getComputedStyle(previewFlight).display === "flex" &&
      Boolean(previewTrailRect) && Boolean(previewSymbolRect) &&
      previewTrailRect.right <= previewSymbolRect.left + .5 &&
      Math.abs((previewTrailRect.top + previewTrailRect.bottom) / 2 -
        (previewSymbolRect.top + previewSymbolRect.bottom) / 2) < 1,
      "target preview places the horizontal trail directly behind the aircraft");
    const originalSymbolScale = symbolScaleRange?.value || "1";
    const stablePreviewWidth = previewSymbolRect?.width;
    if (symbolScaleRange) {
      symbolScaleRange.value = "5";
      symbolScaleRange.dispatchEvent(new Event("input", { bubbles: true }));
    }
    expect(document.querySelector("#targetSymbolScaleOutput")?.value === "5.00×" &&
      Math.abs((previewSymbol?.getBoundingClientRect().width || 0) - stablePreviewWidth) < .5,
      "maximum symbol scale updates its value without resizing the reference preview");
    if (symbolScaleRange) {
      symbolScaleRange.value = "0.25";
      symbolScaleRange.dispatchEvent(new Event("input", { bubbles: true }));
    }
    expect(document.querySelector("#targetSymbolScaleOutput")?.value === "0.25×" &&
      Math.abs((previewSymbol?.getBoundingClientRect().width || 0) - stablePreviewWidth) < .5,
      "minimum symbol scale updates its value without resizing the reference preview");
    if (symbolScaleRange) {
      symbolScaleRange.value = originalSymbolScale;
      symbolScaleRange.dispatchEvent(new Event("input", { bubbles: true }));
    }
    const visibleIconRanges = Array.from(document.querySelectorAll(
      '#profilePanelIcons input[type="range"]')).filter(isVisible);
    expect(visibleIconRanges.length === 3 && visibleIconRanges.every(range =>
      range.getBoundingClientRect().height === visibleIconRanges[0].getBoundingClientRect().height),
      "Icon sliders use one shared range-control geometry");

	document.querySelector('[data-profile-tab="tags"]')?.click();
    sampleSharedList("#tagDefinitionList", "Tags");
    const labelSizeInput = document.querySelector("#tagLabelFontSize");
    expect(Number(labelSizeInput?.value) >= 6, "Tag font size shows pixels rather than a legacy slot number");
    expect(!labelSizeInput.hasAttribute("list") && labelSizeInput.step === "1",
      "Tag font size uses a one-pixel spinner without oversized dropdown suggestions");
    labelSizeInput.focus();
    labelSizeInput.value = "12";
    // Watch the value setter: writing even the same value from a change handler
    // cancels the browser's ongoing native spin-button interaction.
    const nativeValue = Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value");
    let rewrittenValues = 0;
    Object.defineProperty(labelSizeInput, "value", {
      configurable: true,
      get() { return nativeValue.get.call(this); },
      set(value) { ++rewrittenValues; nativeValue.set.call(this, value); }
    });
    for (const direction of [1, 1, 1, -1, -1, -1]) {
      const before = labelSizeInput.valueAsNumber;
      if (direction > 0) labelSizeInput.stepUp(); else labelSizeInput.stepDown();
      labelSizeInput.dispatchEvent(new Event("input", { bubbles: true }));
      labelSizeInput.dispatchEvent(new Event("change", { bubbles: true }));
      expect(labelSizeInput.valueAsNumber === before + direction && document.activeElement === labelSizeInput,
        "Repeated font-size steps preserve focus and move by exactly one pixel");
    }
    expect(rewrittenValues === 0, "Font-size event handlers do not reset the native spinner value");
    delete labelSizeInput.value;
    for (const size of [14, 6, 11]) {
      const saveStart = outbound.length;
      labelSizeInput.value = String(size);
      labelSizeInput.dispatchEvent(new Event("change", { bubbles: true }));
      await waitFor(() => outbound.slice(saveStart).some(message => message.type === "state.save" &&
        message.payload?.profiles?.some(profile => {
          const slot = profile.font?.label_font_size;
          return slot >= 1 && slot <= 5 &&
            profile.font.sizes?.[["one", "two", "three", "four", "five"][slot - 1]] === size;
        })), `Tag font size ${size} persists as pixels while retaining the compatible slot`);
      document.querySelector('[data-profile-tab="colors"]')?.click();
      document.querySelector('[data-profile-tab="tags"]')?.click();
      expect(Number(labelSizeInput.value) === size, `Tag font size ${size} survives navigation`);
    }
    const fitTagBackground = document.querySelector("#tagFitBackgroundToText");
    expect(Boolean(fitTagBackground), "Tags expose the fit-background option");
    const fitSaveStart = outbound.length;
    if (fitTagBackground) {
      fitTagBackground.checked = true;
      fitTagBackground.dispatchEvent(new Event("change", { bubbles: true }));
      await waitFor(() => outbound.slice(fitSaveStart).some(message => message.type === "state.save" &&
        message.payload?.profiles?.some(profile => profile.labels?.fit_background_to_text === true)),
        "Fit-background option persists in the profile");
      document.querySelector('[data-profile-tab="colors"]')?.click();
      document.querySelector('[data-profile-tab="tags"]')?.click();
      expect(document.querySelector("#tagFitBackgroundToText")?.checked, "Fit-background option survives editor navigation");
    }

    sampleVisiblePrimitives();
    expect(["vsid_sid", "vsid_rwy", "vsid_cfl"].every(token =>
      Boolean(document.querySelector(`#tagTokenSelect option[value="${token}"]`))),
      "Tags expose every vSID bridge field");
		expect(["ready_startup", "tobt", "tsat", "ttot", "ctot", "tsac", "asrt", "asat"].every(token =>
			Boolean(document.querySelector(`#tagTokenSelect option[value="${token}"]`))),
			"Tags expose the selected CDM bridge fields without prefixes");
		expect(["cdm_deice", "cdm_tobt_set_by", "cdm_flow_restriction",
			"cdm_ecfmp_restriction", "cdm_manual_ctot"].every(token =>
			!document.querySelector(`#tagTokenSelect option[value="${token}"]`)),
			"Tags omit unused CDM metadata fields");
    const tagBehaviour = document.querySelector(".tag-behaviour-grid");
    const tagBehaviourControls = Array.from(tagBehaviour?.querySelectorAll(".check-field") || []);
    expect(Boolean(tagBehaviour) && tagBehaviour.scrollWidth <= tagBehaviour.clientWidth &&
      tagBehaviourControls.every(control => control.scrollWidth <= control.clientWidth),
      "Tag Options behaviour controls remain contained without text collisions");

    document.querySelector('.rail-button[data-page="profiles"]')?.click();
    sampleSharedList("#profileList", "Profiles");
    sampleVisiblePrimitives();

    document.querySelector('.rail-button[data-page="aviso"]')?.click();
    document.querySelector('[data-aviso-view="geometry"]')?.click();
    sampleSharedList("#avisoGeometryStyleList", "Geometry");
    expect(Boolean(document.querySelector('[data-action="copy-aviso-geometry"]')) &&
      Boolean(document.querySelector('[data-action="paste-aviso-geometry"]')),
      "AVISO geometry exposes shared copy and paste actions");
    const originalGeometryColor = document.querySelector("#avisoGeometryColorHex")?.value;
    document.querySelector('[data-action="copy-aviso-geometry"]')?.click();
    await new Promise(resolve => setTimeout(resolve, 30));
    const changedGeometryColor = document.querySelector("#avisoGeometryColorHex");
    if (changedGeometryColor) {
	  changedGeometryColor.value = "#123456";
	  changedGeometryColor.dispatchEvent(new Event("input", { bubbles: true }));
	}
    document.querySelector('[data-action="paste-aviso-geometry"]')?.click();
    await waitFor(() => document.querySelector("#avisoGeometryColorHex")?.value === originalGeometryColor,
	  "AVISO geometry Copy/Paste round-trips validated paint data");
    sampleVisiblePrimitives();
    document.querySelector('[data-aviso-view="text"]')?.click();
    sampleSharedList("#avisoTextStyleList", "Text");
    expect(Boolean(document.querySelector('[data-action="copy-aviso-text"]')) &&
      Boolean(document.querySelector('[data-action="paste-aviso-text"]')),
      "AVISO text exposes shared copy and paste actions");
    const originalTextFont = document.querySelector("#avisoTextFont")?.value;
    document.querySelector('[data-action="copy-aviso-text"]')?.click();
    await new Promise(resolve => setTimeout(resolve, 30));
    const changedTextFont = document.querySelector("#avisoTextFont");
    if (changedTextFont) {
	  changedTextFont.value = "Courier New";
	  changedTextFont.dispatchEvent(new Event("input", { bubbles: true }));
	}
    document.querySelector('[data-action="paste-aviso-text"]')?.click();
    await waitFor(() => document.querySelector("#avisoTextFont")?.value === originalTextFont,
	  "AVISO text Copy/Paste round-trips validated paint data");
    sampleVisiblePrimitives();

    const palette = document.querySelector(".aviso-palette-control.ui-toggle-group");
    const paletteButtons = Array.from(
      palette?.querySelectorAll(".ui-button.ui-button--toggle[data-aviso-color-palette]") || []
    );
    expect(paletteButtons.length === 3 &&
      paletteButtons.map(button => button.dataset.avisoColorPalette).join(",") === "dark,light,real",
      "AVISO uses one Dark/Light/Real toggle component");
    const paletteRects = paletteButtons.map(button => button.getBoundingClientRect());
    expect(paletteRects.length === 3 &&
      paletteRects.every(rect => Math.abs(rect.width - paletteRects[0].width) < .5 &&
        Math.abs(rect.height - paletteRects[0].height) < .5),
      "AVISO palette options have matching dimensions");
    const paletteRect = palette?.getBoundingClientRect();
    expect(Boolean(paletteRect) && paletteRects.every(rect =>
      Math.abs(rect.top - (paletteRect.top + 1)) < .75 &&
      Math.abs(rect.bottom - (paletteRect.bottom - 1)) < .75),
      "AVISO palette options fill and align within the shared toggle boundary");
    expect(paletteButtons.every(button => {
      const style = getComputedStyle(button);
      return ["flex", "inline-flex"].includes(style.display) && style.alignItems === "center" &&
        style.justifyContent === "center";
    }), "AVISO palette labels use the shared centered button layout");
    const avisoToolbar = document.querySelector(".aviso-toolbar");
    const geometryTab = avisoToolbar?.querySelector('[data-aviso-view="geometry"]');
    const textTab = avisoToolbar?.querySelector('[data-aviso-view="text"]');
    const applyAll = avisoToolbar?.querySelector('[data-action="apply-aviso-all"]');
    const separator = avisoToolbar?.querySelector(".aviso-toolbar-separator");
    const geometryRect = geometryTab?.getBoundingClientRect();
    const textRect = textTab?.getBoundingClientRect();
    const applyRect = applyAll?.getBoundingClientRect();
    const separatorRect = separator?.getBoundingClientRect();
    expect(Boolean(geometryRect && textRect) && Math.abs(textRect.left - geometryRect.right) <= 1.5,
      "Geometry and Text tabs touch as one control");
    expect(Boolean(applyRect && paletteRect) &&
      Math.abs(applyRect.height - paletteRect.height) < 1 &&
      getComputedStyle(applyAll).backgroundColor === getComputedStyle(geometryTab).backgroundColor,
      "Apply to all terrains matches the other toolbar controls");
    expect(Boolean(geometryTab && textTab && applyAll) &&
      [textTab, applyAll, ...paletteButtons].every(button =>
        getComputedStyle(button).fontSize === getComputedStyle(geometryTab).fontSize),
      "All AVISO toolbar buttons use the same font size");
    expect(Boolean(separatorRect && applyRect && paletteRect) &&
      separator?.textContent.trim() === "|" &&
      applyRect.right < separatorRect.left && separatorRect.right < paletteRect.left,
      "A separator sits between Apply to all terrains and the palette controls");
    expect(Boolean(separatorRect && applyRect && paletteRect) &&
      Math.abs((separatorRect.left - applyRect.right) - (paletteRect.left - separatorRect.right)) < 1,
      "Apply and palette controls have equal spacing around the separator");
    const originalPaletteButton = paletteButtons.find(
      button => button.getAttribute("aria-pressed") === "true");
    const alternatePaletteButton = paletteButtons.find(
      button => button.dataset.avisoColorPalette === "real");
    const originalUiTheme = document.documentElement.dataset.uiTheme;
    const originalPageBackground = getComputedStyle(document.documentElement)
      .getPropertyValue("--ui-page-bg").trim();
    expect(Boolean(originalPaletteButton) && paletteButtons.filter(
      button => button.getAttribute("aria-pressed") === "true").length === 1,
      "Dark/Light/Real exposes exactly one active option");
    const sharedFeaturesBeforePalette = JSON.stringify(api.getState().aviso.features);
    const sharedGroupsBeforePalette = JSON.stringify(api.getState().aviso.vsmr_groups);
    alternatePaletteButton?.click();
    expect(JSON.stringify(api.getState().aviso.features) === sharedFeaturesBeforePalette &&
      JSON.stringify(api.getState().aviso.vsmr_groups) === sharedGroupsBeforePalette,
      "Palette switching preserves all shared geometry, text, and groups");
    expect(alternatePaletteButton?.getAttribute("aria-pressed") === "true" &&
      originalPaletteButton?.getAttribute("aria-pressed") === "false" &&
      api.getState().settings?.avisoColorPalette === alternatePaletteButton?.dataset.avisoColorPalette,
      "Dark/Light/Real updates visual, accessible, and application state together");
    expect(document.documentElement.dataset.uiTheme === originalUiTheme &&
      getComputedStyle(document.documentElement).getPropertyValue("--ui-page-bg").trim() ===
        originalPageBackground,
      "AVISO palette changes do not alter the application UI theme");
    originalPaletteButton?.click();

    // Exercise inherited and explicit palettes for every editable color kind.
    const paintState = window.state = { settings: { avisoColorPalette: "dark" } };
    window.normalizeAvisoColorPalette = value => value;
    const paintApi = { apply: applyAvisoPaintChanges, read: effectiveAvisoPaintValue };
    for (const edited of ["dark", "light", "real"]) {
      for (const key of ["fill", "stroke", "marker-color", "text-color", "text-halo-color"]) {
        for (const scenario of [0, 1, 2, 3]) {
          const shared = { [key]: "#112233" };
          if (scenario > 0) shared["palette-overrides"] = { day: { [key]: "#445566" } };
          if (scenario === 2) shared["palette-overrides"].real = { [key]: "#778899" };
          const inline = scenario === 3 ? { [key]: "#334455" } : {};
          const before = Object.fromEntries(["dark", "light", "real"].map(mode =>
            [mode, paintApi.read(shared, inline, key, undefined, mode)]));
          const previous = JSON.parse(JSON.stringify(shared));
          paintState.settings.avisoColorPalette = edited;
          paintApi.apply(shared, { [key]: "#ABCDEF" });
          paintApi.apply(inline, { [key]: "#ABCDEF" }, previous);
          const saved = JSON.parse(JSON.stringify({ shared, inline }));
          for (const mode of ["dark", "light", "real"]) {
            expect(paintApi.read(saved.shared, saved.inline, key, undefined, mode) ===
              (mode === edited ? "#ABCDEF" : before[mode]),
              `Editing ${edited} ${key} preserves ${mode} after save (${scenario})`);
          }
        }
      }
    }

    for (const edited of ["dark", "light", "real"]) {
      const paint = { fill: "#112233", stroke: "#223344",
        "palette-overrides": { day: { fill: "#445566", stroke: "#556677" } } };
      paintState.settings.avisoColorPalette = edited;
      paintApi.apply(paint, { fill: "#ABCDEF" });
      for (const mode of ["dark", "light", "real"]) {
        expect(paintApi.read(null, paint, "stroke", undefined, mode) ===
          (mode === "dark" ? "#223344" : "#556677"),
          `Editing ${edited} fill preserves unedited ${mode} stroke fallback`);
      }
    }

    const completePaletteState = api.getState();
    const legacyAviso = JSON.parse(JSON.stringify(completePaletteState.aviso));
    const sharedFeature = legacyAviso.features[0];
    legacyAviso.features = ["dark", "day", "real"].map((palette, index) => ({
      ...JSON.parse(JSON.stringify(sharedFeature)), id: `legacy-${index}`,
      properties: { ...sharedFeature.properties, color_palettes: [palette], text: `label-${index}` }
    }));
    api.receive({ type: "state.authoritative", payload: {
      settings: completePaletteState.settings, aviso: legacyAviso,
      airport: completePaletteState.airport, avisoFollows: false, reason: "reload"
    } });
    expect(api.getState().aviso.features.length === 1 &&
      api.getState().aviso.features[0].properties.text === "label-1" &&
      !Object.hasOwn(api.getState().aviso.features[0].properties, "color_palettes"),
      "Legacy import keeps Light geometry and text as the shared map");
    api.receive({
      type: "state.authoritative",
      payload: {
        settings: { ...completePaletteState.settings, avisoColorPalette: "dark", avisoColorPalettes: ["dark", "light"] },
        aviso: completePaletteState.aviso,
        airport: completePaletteState.airport,
        avisoFollows: false,
        reason: "reload"
      }
    });
    const unavailableRealButton = document.querySelector('[data-aviso-color-palette="real"]');
    const paletteBeforeDisabledClick = api.getState().settings.avisoColorPalette;
    unavailableRealButton?.click();
    expect(unavailableRealButton?.disabled &&
      getComputedStyle(unavailableRealButton).opacity === "1" &&
      api.getState().settings.avisoColorPalette === paletteBeforeDisabledClick,
      "Unavailable AVISO palettes are gray, disabled, and cannot change state");
    api.receive({
      type: "state.authoritative",
      payload: {
        settings: { ...completePaletteState.settings, avisoColorPalette: "dark", avisoColorPalettes: ["real"] },
        aviso: completePaletteState.aviso,
        airport: "TEST",
        avisoFollows: false,
        reason: "reload"
      }
    });
    expect(api.getState().settings.avisoColorPalette === "real" &&
      document.querySelector('[data-aviso-color-palette="dark"]')?.disabled &&
      document.querySelector('[data-aviso-color-palette="light"]')?.disabled &&
      !document.querySelector('[data-aviso-color-palette="real"]')?.disabled,
      "An airport palette change selects its first valid state and disables missing alternatives");
    api.receive({
      type: "state.authoritative",
      payload: {
        settings: { ...completePaletteState.settings, avisoColorPalette: originalPaletteButton?.dataset.avisoColorPalette, avisoColorPalettes: ["dark", "light", "real"] },
        aviso: completePaletteState.aviso,
        airport: completePaletteState.airport,
        avisoFollows: false,
        reason: "reload"
      }
    });

    document.querySelector('.rail-button[data-page="settings"]')?.click();
    expect(!document.querySelector('[data-action="restore-profiles-backup"]'),
      "legacy profiles backup recovery is absent from the UI");
    const uiThemeButtons = Array.from(document.querySelectorAll(
      '.settings-theme-control .ui-button--toggle[data-ui-color-theme]'));
    const originalUiThemeButton = uiThemeButtons.find(
      button => button.getAttribute("aria-pressed") === "true");
    const alternateUiThemeButton = uiThemeButtons.find(button => button !== originalUiThemeButton);
    expect(uiThemeButtons.length === 2 && Boolean(originalUiThemeButton),
      "Settings provides one accessible Day/Night UI theme control");
    expect(document.querySelector("#runtimeThemeButton") === null,
      "Runtime Menu does not duplicate the UI theme control");
    alternateUiThemeButton?.click();
    expect(document.documentElement.dataset.uiTheme === alternateUiThemeButton?.dataset.uiColorTheme &&
      getComputedStyle(document.documentElement).colorScheme ===
        (alternateUiThemeButton?.dataset.uiColorTheme === "day" ? "light" : "dark") &&
      api.getState().settings?.uiColorTheme === alternateUiThemeButton?.dataset.uiColorTheme,
      "Settings Day/Night applies visual, accessible, and application UI theme state together");
    expect(getComputedStyle(document.documentElement).getPropertyValue("--ui-page-bg").trim() !==
      originalPageBackground &&
      api.getState().settings?.avisoColorPalette === originalPaletteButton?.dataset.avisoColorPalette,
      "UI theme changes shared design colors without changing the AVISO palette");

    const rdfToggle = document.querySelector("#settingsRdfEnabled");
    for (const [id, key] of [["settingsHighlightArrivalStand", "highlightArrivalStand"],
      ["settingsResetStatusAtStand", "resetStatusAtStand"]]) {
      const toggle = document.getElementById(id);
      expect(toggle?.checked, `${key} is available and enabled by default`);
      for (const enabled of [false, true]) {
        const saveStart = outbound.length;
        toggle.checked = enabled;
        toggle.dispatchEvent(new Event("change", { bubbles: true }));
        expect(api.getState().settings?.[key] === enabled, `${key} stages immediately`);
        await waitFor(() => outbound.slice(saveStart).some(message => message.type === "state.save" &&
          message.payload?.settings?.[key] === enabled), `${key} is included in automatic settings saves`);
      }
    }
	const weatherAirports = document.querySelector("#settingsWeatherAirports");
	expect(!document.querySelector("#settingsWeatherDisplayMode") && !("weatherDisplayMode" in api.getState().settings),
	  "METAR detail is automatic with no manual mode setting");
	expect(weatherAirports?.options.length === 2, "METAR settings retain both airport list choices");
	for (const selection of ["single", "all"]) {
	  const saveStart = outbound.length;
	  weatherAirports.value = selection;
	  weatherAirports.dispatchEvent(new Event("change", { bubbles: true }));
	  const all = selection === "all";
	  expect(api.getState().settings.weatherAllAirports === all, "METAR grouping stages immediately");
	  await waitFor(() => outbound.slice(saveStart).some(message => message.type === "state.save" &&
	    message.payload?.settings?.weatherAllAirports === all), "METAR grouping is included in saved settings");
	}
    const northToggle = document.querySelector("#settingsShowNorthIndicator");
    expect(northToggle?.checked, "Settings exposes the automatic north indicator, enabled by default");
    for (const enabled of [false, true]) {
      const saveStart = outbound.length;
      northToggle.checked = enabled;
      northToggle.dispatchEvent(new Event("change", { bubbles: true }));
      expect(api.getState().settings?.showNorthIndicator === enabled,
        "North indicator visibility stages immediately");
      await waitFor(() => outbound.slice(saveStart).some(message => message.type === "state.save" &&
        message.payload?.settings?.showNorthIndicator === enabled),
        "North indicator visibility is included in automatic settings saves");
    }
    expect(Boolean(rdfToggle) && rdfToggle.checked,
      "Settings exposes the native RDF toggle, enabled by default");
    rdfToggle.checked = false;
    rdfToggle.dispatchEvent(new Event("change", { bubbles: true }));
    expect(api.getState().settings?.rdfEnabled === false,
      "clearing the native RDF toggle stages the disabled state");
    rdfToggle.checked = true;
    rdfToggle.dispatchEvent(new Event("change", { bubbles: true }));
    expect(api.getState().settings?.rdfEnabled === true,
      "re-checking the native RDF toggle stages the enabled state");
    expect(Boolean(iconPreviewStage) &&
      getComputedStyle(iconPreviewStage).backgroundColor !== initialIconPreviewBackground,
      "target icon preview follows the selected Day/Night UI background");
    originalUiThemeButton?.click();
    expect(document.documentElement.dataset.uiTheme === originalUiTheme,
      "switching back restores the original UI theme");

    const settingsLayout = document.querySelector(".settings-page .settings-layout");
    const displayBounds = document.querySelector(".settings-page .display-group")
      ?.getBoundingClientRect();
    const filesBounds = document.querySelector(".settings-page .files-group")
      ?.getBoundingClientRect();
    const updaterBounds = document.querySelector(".settings-page .updater-general-group")
      ?.getBoundingClientRect();
    const settingsLeft = displayBounds?.left;
    expect(Boolean(displayBounds && filesBounds && updaterBounds) &&
      Math.abs(displayBounds.top - filesBounds.top) < 1 &&
      Math.abs(displayBounds.width - filesBounds.width) < 1 &&
      Math.abs(displayBounds.height - filesBounds.height) < 1,
      "Display and Data files form equal-sized cards on the top row");
    expect(Boolean(displayBounds && filesBounds && updaterBounds) &&
      updaterBounds.top >= Math.max(displayBounds.bottom, filesBounds.bottom) &&
      Math.abs(updaterBounds.left - displayBounds.left) < 1 &&
      Math.abs(updaterBounds.right - filesBounds.right) < 1,
      "Automatic updates spans the full row below Display and Data files");
    const displayLabel = document.querySelector(".settings-page .display-group .check-field");
    const updaterLabel = document.querySelector(".settings-page .updater-general-group .check-field");
    const updaterVersion = document.querySelector(".settings-page .updater-general-heading > span");
    const updaterNotice = document.querySelector(".settings-page .update-notice");
    const displayTextSize = displayLabel
      ? Number.parseFloat(getComputedStyle(displayLabel).fontSize) : NaN;
    expect(Boolean(displayLabel && updaterLabel && updaterVersion && updaterNotice) &&
      [updaterLabel, updaterVersion, updaterNotice].every(element =>
      Math.abs(Number.parseFloat(getComputedStyle(element).fontSize) - displayTextSize) < .5),
      "Automatic update labels, version and notice match the Settings text size");
    if (settingsLayout) {
      settingsLayout.scrollTop = settingsLayout.scrollHeight;
      const actionsBottom = document.querySelector(".settings-page .updater-general-actions")
        ?.getBoundingClientRect().bottom;
      expect(Number.isFinite(actionsBottom) &&
        actionsBottom <= settingsLayout.getBoundingClientRect().bottom + 1,
        "Automatic update actions remain reachable when Settings scrolls");
      settingsLayout.scrollTop = 0;
    }
    groupsButton?.click();
    const groupsLeft = document.querySelector(".groups-page .master-panel")
      ?.getBoundingClientRect().left;
    document.querySelector('.rail-button[data-page="profiles"]')?.click();
    const profilesLeft = document.querySelector(".profiles-page .master-panel")
      ?.getBoundingClientRect().left;
    expect([settingsLeft, groupsLeft, profilesLeft].every(Number.isFinite) &&
      Math.max(settingsLeft, groupsLeft, profilesLeft) -
        Math.min(settingsLeft, groupsLeft, profilesLeft) < .5,
      "Groups and Settings share the standard page-left offset");
    groupsButton?.click();
    sampleSharedList("#avisoGroupList", "Groups");
    sampleVisiblePrimitives();

    document.querySelector('.rail-button[data-page="alerts"]')?.click();
    const collisionAlertToggle = document.querySelector('[data-alert-type="SG COLLISION"]');
    const offTrackAlertToggle = document.querySelector('[data-alert-type="OFF TRACK"]');
    expect(Boolean(collisionAlertToggle && offTrackAlertToggle),
      "Smart Ground collision and Off Track have independent switches in the existing Alerts settings");
    if (collisionAlertToggle && offTrackAlertToggle) {
      const initiallyCollisionEnabled = collisionAlertToggle.checked;
      const initiallyOffTrackEnabled = offTrackAlertToggle.checked;
      const activeInactiveAlerts = () => {
        const snapshot = api.getState();
        return snapshot.profiles.find(profile => profile.name === snapshot.activeProfile)?.rimcas?.inactive_alerts || [];
      };
      collisionAlertToggle.click();
      await waitFor(() => activeInactiveAlerts().includes("SG COLLISION") === initiallyCollisionEnabled,
        "Changing Smart Ground collision stages its own inactive-alert setting");
      expect(document.querySelector('[data-alert-type="OFF TRACK"]')?.checked === initiallyOffTrackEnabled,
        "Changing collision does not change the Off Track setting");
      document.querySelector('[data-alert-type="SG COLLISION"]')?.click();
      await waitFor(() => activeInactiveAlerts().includes("SG COLLISION") === !initiallyCollisionEnabled,
        "Smart Ground collision setting can be restored independently");
    }
    const alertRunwayRows = Array.from(document.querySelectorAll(
      "#alertRunwayTable [data-alert-runway-index]"));
    expect(alertRunwayRows.length > 0 && alertRunwayRows.every(row =>
      row.querySelector("[data-alert-runway-name]")?.readOnly &&
      row.querySelector("[data-alert-runway-arr]")?.disabled &&
      row.querySelector("[data-alert-runway-dep]")?.disabled &&
      !row.querySelector("[data-alert-runway-closed]")?.disabled),
      "RIMCAS runway pairs and ARR/DEP assignments are read-only while Closed remains editable");
    expect(!document.querySelector('[data-action="alert-runways-all-arr"]') &&
      !document.querySelector('[data-action="alert-runways-all-dep"]') &&
      !document.querySelector('[data-action="new-alert-runway"]') &&
      !document.querySelector('[data-action="remove-alert-runway"]'),
      "RIMCAS does not expose manual controls for EuroScope-owned runway assignments");

    const referenceListSample = sharedListSamples[0];
    const rowHeightToken = Number.parseFloat(getComputedStyle(document.documentElement)
      .getPropertyValue("--ui-list-row-height"));
    expect(sharedListSamples.length === 6, "all six requested list types are audited");
    expect(sharedListSamples.every(sample =>
      Math.abs(sample.rowHeight - referenceListSample.rowHeight) < .5 &&
      sample.rowSignature === referenceListSample.rowSignature),
      "all list types share row height, spacing, typography, and border geometry");
    expect(Number.isFinite(rowHeightToken) && sharedListSamples.every(sample =>
      Math.abs(sample.rowHeight - rowHeightToken) < .5),
      "all list rows are sized by the shared list-height token");
    expect(sharedListSamples.every(sample =>
      Math.abs(sample.listWidth - referenceListSample.listWidth) < 1),
      "all list types use the same master-list width");

    const rootStyle = getComputedStyle(document.documentElement);
    const controlHeightToken = Number.parseFloat(rootStyle.getPropertyValue("--ui-control-height"));
    const controlRadiusToken = Number.parseFloat(rootStyle.getPropertyValue("--ui-control-radius"));
    const sampledControlKinds = new Set(formControlSamples.map(sample => sample.kind));
    expect(["text", "search", "number", "select"].every(kind => sampledControlKinds.has(kind)),
      "text, search, number, and select controls are covered while visible");
    const mismatchedFormControls = formControlSamples.filter(sample =>
      Math.abs(sample.height - controlHeightToken) >= .5 ||
      Math.abs(sample.radius - controlRadiusToken) >= .5);
    expect(formControlSamples.length > 0 && mismatchedFormControls.length === 0,
      `single-line form controls use the shared height and radius tokens${
        mismatchedFormControls.length ? `: ${mismatchedFormControls.map(sample =>
          `${sample.id || sample.kind} ${sample.height}px/${sample.radius}px`).join(", ")}` : ""}`);
    expect(formControlSamples.every(sample =>
      sample.focusBorderColor !== sample.baseBorderColor && sample.focusBoxShadow !== "none"),
      "single-line form controls use the shared visible focus treatment");
    const focusSignatures = new Set(formControlSamples.map(sample =>
      `${sample.focusBorderColor}|${sample.focusBoxShadow}`));
    expect(focusSignatures.size === 1,
      "single-line form controls resolve one shared focus style");

    const panelTitleHeightToken = Number.parseFloat(
      rootStyle.getPropertyValue("--ui-panel-title-height"));
    expect(panelSamples.length > 0 && new Set(
      panelSamples.map(sample => sample.signature)).size === 1,
      "visible panels share one border, radius, and background contract");
    expect(panelSamples.every(sample => sample.titleHeight === null ||
      Math.abs(sample.titleHeight - panelTitleHeightToken) < .5),
      "visible panel titles use the shared title-height token");

    const unsharedActionButtons = Array.from(document.querySelectorAll("button[data-action]"))
      .filter(button => !button.classList.contains("ui-button"));
    expect(unsharedActionButtons.length === 0,
      `all action buttons use the shared button component${unsharedActionButtons.length
        ? `: ${unsharedActionButtons.map(button => button.dataset.action).join(", ")}` : ""}`);
    const unownedButtons = Array.from(document.querySelectorAll("button")).filter(button =>
      !button.matches(
        ".ui-button, .ui-list__row, .ui-list__heading, .ui-list__selection, .ui-field-control"));
    expect(unownedButtons.length === 0,
      `every button belongs to a shared component${unownedButtons.length
        ? `: ${unownedButtons.map(button => button.id || button.className).join(", ")}` : ""}`);
    expect(!document.querySelector(
      'button :is(button, input, select, textarea, a[href], [role="button"], [role="checkbox"], [role="switch"])'),
      "shared buttons never contain a second interactive control");
    expect(Array.from(document.querySelectorAll('[role="tab"]')).every(button =>
      button.matches(".ui-button.ui-button--tab")),
      "all tabs use the shared tab-button variant");

    expect(document.querySelector("#updateProtectModifiedAviso")?.checked &&
      document.querySelector("#updateProtectModifiedAviso")?.disabled,
      "file updater cannot disable user-configuration protection");
    document.activeElement?.blur();
    api.receive({ version: 1, id: "layered-reset-baseline", type: "state.authoritative",
      payload: { ...structuredClone(initial), reason: "reload", airport: "TEST" } });
    const resetStart = outbound.length;
    api.receive({ version: 1, id: "layered-reset", type: "resource.loaded", payload: {
      resource: "aviso", source: "bundled defaults", data: structuredClone(initial.aviso)
    } });
    api.receive({ version: 1, id: "layered-reset", type: "resource.loaded", payload: {
      resource: "profiles", source: "bundled defaults", data: structuredClone(initial.profiles)
    } });
    await waitFor(() => outbound.slice(resetStart).some(message => message.type === "state.save" &&
      message.payload.resetProfileOverrides === true && message.payload.resetAvisoOverrides === true &&
      message.payload.aviso?.type === "FeatureCollection"),
      "reset sends explicit override-removal intent even when effective values equal defaults");
    await waitFor(() => api.getState().resetProfileOverrides === false &&
      api.getState().resetAvisoOverrides === false,
      "successful reset acknowledgement clears reset intent for subsequent saves");

    // Scoped resets must never fall through to the full-defaults import path.
    const resetFixture = structuredClone(initial);
    const defaultProfile = resetFixture.profiles.find(profile => profile.name === "Default")
      || resetFixture.profiles.find(profile => profile.name);
    const expectedDefault = structuredClone(defaultProfile);
    defaultProfile.targets.symbol_scale = 4.5;
    defaultProfile.labels.fit_background_to_text = !Boolean(defaultProfile.labels.fit_background_to_text);
    const preservedLabels = JSON.stringify(defaultProfile.labels);
    resetFixture.activeProfile = defaultProfile.name;
    api.receive({ version: 1, id: "section-reset-baseline", type: "state.authoritative",
      payload: { ...resetFixture, reason: "reload" } });
    api.open("display");
    document.querySelector('[data-profile-tab="icons"]').click();
    const oldConfirm = window.confirm;
    try {
      window.confirm = () => false;
      const cancelStart = outbound.length;
      document.querySelector('[data-editor="icons"][data-action="reset-editor-section"]').click();
      expect(!outbound.slice(cancelStart).some(message => message.type === "state.reset"),
        "cancelled scoped reset does not request defaults");
      window.confirm = () => true;
      const sectionStart = outbound.length;
      document.querySelector('[data-editor="icons"][data-action="reset-editor-section"]').click();
      await waitFor(() => api.getState().profiles.find(profile => profile.name === defaultProfile.name)
        ?.targets?.symbol_scale === expectedDefault.targets.symbol_scale, "icons reset uses bundled profile defaults");
      await waitFor(() => outbound.slice(sectionStart).some(message => message.type === "state.save"),
        "scoped reset is automatically saved");
      await waitFor(() => !document.querySelector("#reloadButton")?.disabled,
        "icons reset save is acknowledged");
      expect(JSON.stringify(api.getState().profiles.find(profile => profile.name === defaultProfile.name)?.labels) === preservedLabels,
        "icons reset preserves tag customizations");
      expect(JSON.stringify(api.getState().aviso) === JSON.stringify(resetFixture.aviso),
        "profile section reset does not import the AVISO sent alongside defaults");
      expect(outbound.slice(sectionStart).filter(message => message.type === "state.save")
        .every(message => !message.payload.resetProfileOverrides && !message.payload.resetAvisoOverrides),
        "section resets never clear all profile or AVISO overrides");
      const completed = outbound.slice(sectionStart).find(message => message.type === "state.reset");
      if (completed) api.receive({ version: 1, id: completed.id, type: "resource.loaded", payload: {
        resource: "profiles", source: "bundled defaults", data: structuredClone(initial.profiles)
      } });
      expect(JSON.stringify(api.getState().profiles.find(profile => profile.name === defaultProfile.name)?.labels) === preservedLabels,
        "duplicate reset replies cannot become a global reset");
      for (const [kind, tab, list, selector] of [
        ["colors", "colors", "colorTree", "[data-color-path]"],
        ["tags", "tags", "tagDefinitionList", "[data-tag-id]"]
      ]) {
        document.querySelector(`[data-profile-tab="${tab}"]`).click();
        const beforeSelect = JSON.stringify(api.getState().profiles);
        document.querySelector(`[data-editor="${kind}"][data-action="select-all-editor"]`).click();
        const rows = [...document.querySelectorAll(`#${list} ${selector}`)].filter(row => row.matches(".ui-list__row"));
        expect(rows.length > 1 && rows.every(row => row.getAttribute("aria-selected") === "true" || row.classList.contains("selected")),
          `${kind} Select All includes every selectable row`);
        expect(JSON.stringify(api.getState().profiles) === beforeSelect, `${kind} Select All does not edit settings`);
      }
      // Reset map paint only; keep custom styles, coordinates, other palettes and profiles.
      const alertFixture = structuredClone(initial);
      alertFixture.activeProfile = defaultProfile.name;
      const alertProfile = alertFixture.profiles.find(profile => profile.name === defaultProfile.name);
      alertProfile.rimcas.timer = [99, 88, 77, 66, 0];
      alertProfile.rimcas.runways = [{ name: "09L/27R", arr: true, dep: false, closed: true }];
      alertProfile.rimcas.visibility = "lvp";
      api.receive({ version: 1, id: "alerts-reset-baseline", type: "state.authoritative",
        payload: { ...alertFixture, reason: "reload" } });
      api.open("alerts");
      const beforeAlertReset = api.getState().profiles.find(profile => profile.name === defaultProfile.name).rimcas;
      const alertResetStart = outbound.length;
      document.querySelector('[data-editor="alerts"][data-action="reset-editor-section"]').click();
      await waitFor(() => outbound.slice(alertResetStart).some(message => message.type === "state.save"), "alert reset is saved");
      await waitFor(() => !document.querySelector("#reloadButton")?.disabled, "alert reset save is acknowledged");
      await waitFor(() => JSON.stringify(api.getState().profiles.find(profile => profile.name === defaultProfile.name).rimcas.timer)
        === JSON.stringify(expectedDefault.rimcas.timer), "alert reset restores default timers");
      const afterAlertReset = api.getState().profiles.find(profile => profile.name === defaultProfile.name).rimcas;
      expect(JSON.stringify(afterAlertReset.runways) === JSON.stringify(beforeAlertReset.runways) &&
        afterAlertReset.visibility === beforeAlertReset.visibility, "alert reset preserves runway closures, assignments and LVP");

      const mapFixture = structuredClone(initial);
      mapFixture.airport = initial.aviso.metadata?.airport || "LFPG";
      mapFixture.settings.avisoColorPalette = "dark";
      mapFixture.aviso.styles["surface.taxiway"].paint.fill = "#123456";
      mapFixture.aviso.styles["surface.taxiway"].paint["fill-opacity"] = 0.25;
      mapFixture.aviso.features.filter(feature => feature.properties?.style_id === "surface.taxiway")
        .forEach(feature => { feature.properties["fill-opacity"] = 0.15; });
      mapFixture.aviso.styles["surface.taxiway"].paint["palette-overrides"].real.fill = "#654321";
      mapFixture.aviso.styles["custom.test"] = { name: "Custom", object_type: "Area", paint: { fill: "#987654" } };
      api.receive({ version: 1, id: "map-reset-baseline", type: "state.authoritative",
        payload: { ...mapFixture, reason: "reload" } });
      api.open("aviso");
      for (const [kind, list] of [["geometry", "avisoGeometryStyleList"], ["text", "avisoTextStyleList"]]) {
        document.querySelector(`[data-aviso-view="${kind}"]`).click();
        const beforeSelect = JSON.stringify(api.getState().aviso);
        document.querySelector(`[data-editor="${kind}"][data-action="select-all-editor"]`).click();
        const selectors = [...document.querySelectorAll(`#${list} .ui-list__selection`)];
        expect(selectors.length > 0 && selectors.every(row => row.getAttribute("aria-pressed") === "true"),
          `${kind} Select All includes every style`);
        expect(JSON.stringify(api.getState().aviso) === beforeSelect, `${kind} Select All does not edit the map`);
      }
      document.querySelector('[data-aviso-view="geometry"]').click();
      const beforeMapReset = api.getState();
      const mapResetStart = outbound.length;
      document.querySelector('[data-editor="geometry"][data-action="reset-editor-section"]').click();
      await waitFor(() => api.getState().aviso.styles["surface.taxiway"].paint.fill ===
        initial.aviso.styles["surface.taxiway"].paint.fill, "geometry reset restores the selected palette");
      await waitFor(() => outbound.slice(mapResetStart).some(message => message.type === "state.save"), "map reset is saved");
      await waitFor(() => !document.querySelector("#reloadButton")?.disabled, "map reset save is acknowledged");
      const afterMapReset = api.getState();
      expect(afterMapReset.aviso.styles["surface.taxiway"].paint["fill-opacity"] ===
        (initial.aviso.styles["surface.taxiway"].paint["fill-opacity"] ?? 1), "geometry reset restores default opacity, including implicit opaque defaults");
      expect(afterMapReset.aviso.features.filter(feature => feature.properties?.style_id === "surface.taxiway")
        .every(feature => feature.properties["fill-opacity"] === (initial.aviso.styles["surface.taxiway"].paint["fill-opacity"] ?? 1)),
        "geometry reset replaces feature-level opacity overrides too");
      expect(afterMapReset.aviso.styles["surface.taxiway"].paint["palette-overrides"].real.fill === "#654321",
        "geometry reset preserves other palettes");
      expect(afterMapReset.aviso.styles["custom.test"].paint.fill === "#987654", "geometry reset preserves custom styles");
      expect(JSON.stringify(afterMapReset.profiles) === JSON.stringify(beforeMapReset.profiles), "geometry reset preserves profiles");
      expect(JSON.stringify(afterMapReset.aviso.features.map(feature => [feature.id, feature.geometry])) ===
        JSON.stringify(beforeMapReset.aviso.features.map(feature => [feature.id, feature.geometry])), "geometry reset preserves coordinates and feature identities");
      document.querySelector('[data-aviso-geometry-style="__aviso_background__"]')?.click();
      const backgroundOpacity = document.querySelector("#avisoGeometryColorOpacity");
      expect(!backgroundOpacity?.closest(".opacity-channel")?.hidden, "Background exposes an opacity control");
      backgroundOpacity.value = "25";
      const opacitySaveStart = outbound.length;
      backgroundOpacity.dispatchEvent(new Event("input", { bubbles: true }));
      await waitFor(() => api.getState().aviso.metadata.background_opacities.dark === 0.25, "Background opacity is saved");
      await waitFor(() => outbound.slice(opacitySaveStart).some(message => message.type === "state.save"), "Background opacity emits its save request");
      await waitFor(() => !document.querySelector("#reloadButton")?.disabled, "Background opacity save is acknowledged before Reset");
      expect(api.getState().aviso.metadata.background_opacities.light === 1, "Background opacity keeps other palettes unchanged");
      const backgroundResetStart = outbound.length;
      document.querySelector('[data-editor="geometry"][data-action="reset-editor-section"]').click();
      await waitFor(() => api.getState().aviso.metadata.background_opacities.dark === 1, "Background Reset restores opaque default");
      await waitFor(() => outbound.slice(backgroundResetStart).some(message => message.type === "state.save"), "Background Reset emits its save request");
      await waitFor(() => !document.querySelector("#reloadButton")?.disabled, "Background Reset save is acknowledged before global apply");
      const beforeGlobal = JSON.stringify(api.getState().aviso.features);
      const globalStart = outbound.length;
      document.querySelector('[data-action="apply-aviso-all"]')?.click();
      await waitFor(() => outbound.slice(globalStart).some(message => message.payload?.applyAvisoToAll), "Apply to all terrains sends a native command");
      const globalCommand = outbound.slice(globalStart).find(message => message.payload?.applyAvisoToAll);
      const appearance = globalCommand?.payload?.applyAvisoToAll;
      expect(globalCommand?.payload?.replaceLocalAppearance === true, "Explicit global application supersedes older local edits on matching fields");
      expect(document.querySelector('[data-action="apply-aviso-all"]')?.closest('.aviso-toolbar'),
        "Apply to all terrains is in the shared Geometry/Text/palette toolbar");
      expect(appearance?.palette === "dark" && appearance?.metadata?.background_opacities?.dark === 1 &&
        appearance?.styles?.["surface.taxiway"]?.paint && !Object.hasOwn(appearance || {}, "features") && !Object.hasOwn(appearance || {}, "vsmr_groups"),
        "Global transfer contains visual settings only, never geometry or group visibility");
      expect(JSON.stringify(api.getState().aviso.features) === beforeGlobal, "Applying global settings does not mutate browser geometry");
      if (globalCommand) api.receive({ version: 1, id: globalCommand.id, type: "state.ack", payload: { action: "settings.update", message: "Settings applied" } });
      const realFixture = structuredClone(mapFixture);
      realFixture.settings.avisoColorPalette = "real";
      realFixture.aviso.metadata.color_palettes = ["dark", "light", "real"];
      api.receive({ version: 1, id: globalCommand?.id || "global-real-fixture", type: "state.authoritative", payload: { ...realFixture, reason: "reload" } });
      const realGlobalStart = outbound.length;
      document.querySelector('[data-action="apply-aviso-all"]').click();
      await waitFor(() => outbound.slice(realGlobalStart).some(message => message.payload?.applyAvisoToAll), "Real global application sends a command");
      const realCommand = outbound.slice(realGlobalStart).find(message => message.payload?.applyAvisoToAll);
      const realAppearance = realCommand?.payload?.applyAvisoToAll;
      expect(realAppearance?.palette === "real" && !realAppearance.metadata?.background_colors &&
        Object.values(realAppearance.styles || {}).every(style => !style.paint.fill && !style.paint.stroke && !style.paint["text-color"] && !style.paint["palette-overrides"]),
        "Real applies common text/geometry settings without copying airport-specific colors");
      expect(Object.values(appearance?.styles || {}).some(style => Object.hasOwn(style.paint, "text-size") || Object.hasOwn(style.paint, "text-font")),
        "Shared toolbar application includes Text settings as well as Geometry");
      if (realCommand) api.receive({ version: 1, id: realCommand.id, type: "state.ack", payload: { action: "settings.update", message: "Settings applied" } });
      if (realCommand) api.receive({ version: 1, id: realCommand.id, type: "state.authoritative", payload: { ...realFixture, reason: "reload" } });
    } finally { window.confirm = oldConfirm; }

    await runPreviewTests(api, expect, { initial, outbound, waitFor });
    await runSourcesTests(api, expect, { initial, outbound, waitFor });
    await runHistoryTests(api, expect, { initial, outbound, waitFor });
    const portable = structuredClone(authoritative);
    portable.reason = "reload";
    portable.configRevision = "original";
    portable.settings.managedProfiles = true;
    portable.settings.configSnapshots = [{ id: "backup1", label: "Previous settings" }];
    portable.settings.connectionStatus = "Offline";
    portable.settings.resolutionPreset = "4k";
    const mixed = portable.profiles.filter(record => record.name);
    if (mixed.length === 1) {
      const second = structuredClone(mixed[0]);
      second.name = "Other profile";
      portable.profiles.push(second);
      mixed.push(second);
    }
    mixed[0].targets ||= {};
    mixed[1].targets ||= {};
    mixed[0].targets.small_icon_boost_resolution_preset = "4k";
    mixed[1].targets.small_icon_boost_resolution_preset = "1080p";
    api.receive({ version: 1, id: "portable", type: "state.authoritative", payload: portable });
    api.open("settings");
    expect(document.querySelector("#connectionStatus")?.textContent === "Offline",
      "Connection status is supplied by the active host");
    const toolsStart = outbound.length;
    const tool = id => document.getElementById(id);
    tool("configExport").click();
    const exported = outbound.at(-1);
    expect(exported.type === "config.export" && !exported.payload.profiles, "Export requests the verified native settings");
    api.receive({version: 1, type: "state.ack", id: exported.id, payload: { message: "Settings exported" }});
    const oldDiagnosticConfirm = window.confirm;
    window.confirm = () => true;
    try { tool("diagnosticExport").click(); } finally { window.confirm = oldDiagnosticConfirm; }
    expect(outbound.at(-1).type === "diagnostics.export", "Diagnostics are exported on explicit confirmation");
    api.receive({version: 1, type: "state.ack", id: outbound.at(-1).id, payload: { message: "Diagnostics exported" }});
    const reviewSettings = () => {
      tool("configImport").click();
      const request = outbound.at(-1);
      expect(request.type === "config.import", "Import opens a native picker");
      api.receive({version: 1, type: "config.review", id: request.id, payload: { profiles: 2, sections: ["profiles", "airports"] }});
      expect(tool("configImportDialog").open && tool("configImportSummary").textContent.includes("2"),
        "Import offers a preview before any settings change");
      return request;
    };
    reviewSettings();
    tool("configImportDialog").close();
    await waitFor(() => outbound.at(-1)?.type === "config.discard", "Cancelling abandons the reviewed import");
    const reviewed = reviewSettings();
    tool("configImportConfirm").click();
    const merged = outbound.at(-1);
    expect(merged.type === "config.apply" && merged.payload.importId === reviewed.id &&
      merged.payload.configRevision === portable.configRevision, "Import confirms only the reviewed settings revision");
    api.receive({version: 1, type: "state.authoritative", id: merged.id, payload: portable });
    expect(!outbound.slice(toolsStart).some(message => message.type === "state.save"), "Transfer commands do not autosave");
    const connectionStart = outbound.length;
    const activeSettingsInput = document.querySelector("#settingsWeatherAirports");
    activeSettingsInput.focus();
    api.receive({ version: 1, type: "connection.state", payload: { connectionStatus: "Connected" } });
    expect(document.querySelector("#connectionStatus")?.textContent === "Connected" &&
      document.activeElement === activeSettingsInput && outbound.length === connectionStart,
      "A connectivity refresh updates its own field without moving focus or saving");
    for (const sound of ["pdc", "timer"]) {
      document.querySelector('[data-action="test-' + sound + '-audio"]').click();
      expect(outbound.at(-1)?.type === "audio.test" && outbound.at(-1)?.payload?.sound === sound,
        "Sound tests use the corresponding native playback path");
    }
    document.querySelector("#configRestoreButton").click();
    expect(document.querySelector("#configRestoreDialog").open, "Backup chooser opens only after explicit request");
    document.querySelector('[data-action="restore-config-snapshot"]').click();
    const restore = outbound.at(-1);
    expect(restore?.type === "config.restore" && restore.payload.id === "backup1" &&
      restore.payload.configRevision === "original", "Restoration carries a backup ID and expected revision");
    api.receive({ version: 1, id: restore.id, type: "state.authoritative", payload:
      { ...portable, configRevision: "restored", settings: { ...portable.settings, managedProfiles: false } } });
    expect(document.querySelector("#configRestoreButton").disabled &&
      document.querySelector('.settings-recovery-actions [data-action="restore-bundled-defaults"]').disabled,
      "External profiles cannot be overwritten by managed backup or factory reset");
    api.receive({ version: 1, id: "managed", type: "state.authoritative", payload: portable });

    const eyeStart = outbound.length;
    document.querySelector("#runtimeGroupsButton").click();
    document.querySelector('[data-runtime-group="browser-hostile-group"]')?.click();
    const eye = outbound.slice(eyeStart).find(message => message.type === "aviso.group.visibility");
    expect(eye && eye.payload.visible === false, "Visibility is submitted to the runtime");
    const switched = structuredClone(portable);
    switched.aviso.vsmr_groups[0].visible = false;
    api.receive({ version: 1, id: eye?.id, type: "state.authoritative", payload:
      { ...switched, reason: "group", configRevision: "group-change" } });
    await new Promise(resolve => setTimeout(resolve, 180));
    expect(!outbound.slice(eyeStart).some(message => message.type === "state.save"),
      "Visibility does not trigger a second map save");
    weatherAirports.value = "single";
    weatherAirports.dispatchEvent(new Event("change", { bubbles: true }));
    const closeStart = outbound.length;
    document.querySelector("#closeButton").click();
    const firstSave = outbound.slice(closeStart).find(message => message.type === "state.save");
    expect(firstSave && !firstSave.payload.aviso && firstSave.payload.configRevision === "group-change" &&
      firstSave.payload.profiles.find(record => record.name === mixed[1].name)?.targets?.small_icon_boost_resolution_preset === "1080p",
      "An immediate close flushes settings without changing other profiles or resending the map");
    expect(!document.querySelector("#controlWindow").classList.contains("hidden"),
      "Close waits for a durable save acknowledgement");
    api.receive({ version: 1, id: firstSave.id, type: "state.error", payload: { message: "Disk busy" } });
    expect(document.querySelector("#saveStatus").textContent === "Not saved" &&
      !document.querySelector("#controlWindow").classList.contains("hidden"), "Save failure keeps edits visible");
    document.querySelector('[data-action="retry-save"]').click();
    await waitFor(() => outbound.slice(closeStart).filter(message => message.type === "state.save").length === 2 &&
      document.querySelector("#saveStatus").textContent === "Saved", "Retry saves the retained edits");
    weatherAirports.value = "all";
    weatherAirports.dispatchEvent(new Event("change", { bubbles: true }));
    api.receive({ version: 1, type: "window.close.request", payload: {} });
    await waitFor(() => document.querySelector("#controlWindow").classList.contains("hidden"),
      "Native close requests also flush edits before closing");
  } catch (error) {
    failures.push(`unexpected browser exception: ${error?.stack || error}`);
  }

  result.dataset.status = failures.length ? "failed" : "passed";
  result.textContent = failures.length ? failures.join("\n") : "Control Center browser tests passed";
  document.documentElement.dataset.vsmrBrowserTests = result.dataset.status;
})();
