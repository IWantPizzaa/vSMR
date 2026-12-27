# vSMR 2.1 for EuroScope

vSMR is a configurable surface-movement radar plug-in for 32-bit EuroScope. It provides airport surface displays, aircraft tags and symbols, AVISO maps, RIMCAS alerts, native inset windows, CDM data, and PDC (departure clearance) and message workflows through the French vACC's PINEDE datalink server.

Current source version: **2.1.0**. Release artifacts are prepared from clean committed source. Bundled third-party assets retain the licenses and attributions in `vSMR/data/Licenses/`.

> Verify the active airport, profile, AVISO map, runway configuration, and alerts before controlling. Development and validation-only packages are not official releases.

[Documentation](https://github.com/IWantPizzaa/vSMR/wiki) | [Releases](https://github.com/IWantPizzaa/vSMR/releases) | [Changelog](CHANGELOG.md) | [Report an issue](https://github.com/IWantPizzaa/vSMR/issues)

## Highlights

- Configurable surface radar with NOVA, aircraft-icon, Triangle, and Diamond targets
- Normal and detailed tags with status-specific layouts, structured color rules, and optional per-line backgrounds
- 160 bundled AVISO airport maps, with shared geometry/text editing and airport-specific palettes
- Resolution presets for AVISO rendering and aircraft symbols/tag spacing, without resizing configured tag fonts, menus or other UI
- Automatic RIMCAS runway assignment from EuroScope's active-airport runway selection
- AVISO, SRW, Weather, and Timer inset windows; uncorrelated tags can open EuroScope's acquisition or correlation menu with either mouse button.
- The Control Center's **Keep AVISO window placement** option keeps its screen position and size when switching airports or opening another ASR; the map recenters on the new airport. The option is saved in EuroScope's vSMR settings.
- Weather detail adapts automatically to the window size and number of airports, with the live ATIS letter and frequency when available. Settings let you choose all open AVISO airports, including CoFrance insets, or one airport at a time. Title-bar arrows switch airport/page without resizing the window; the airport grouping choice is saved with the ASR.
- Opening the HP tag editor immediately sets a ground aircraft to Taxi, even if the point selection is cancelled. Existing scratchpad text and real assigned speeds are preserved; EuroScope ownership restrictions still apply.
- Timer and PDC notification sounds use the files in `vSMR_Data/Audio`, with built-in fallbacks if those files are missing or cannot be played. If alerts remain silent, check the Windows output device and EuroScope's volume/mute setting in the Volume Mixer; vSMR does not override them.
- CDM bridge integration and PDC through PINEDE. Pilots request their clearance from LFXX; PINEDE sends each request to the controller responsible for the departure airport (delivery, then ramp, ground, tower, approach and centre, top-down) and sends every uplink itself. Connect from the runtime menu's PDC section with your PINEDE key; the station is your EuroScope callsign. The server address defaults to `https://api.cpdlc.vatsim.fr` and can be changed with the `pdc_server_url` EuroScope setting (https, or http to this machine for a test server). PINEDE takes one client per station: while DMAN publishes your callsign as the station whose PDC it handles (`dman/pdc_station` on the plug-in bridge), vSMR neither polls PINEDE nor logs off, and its PDC section reads **DMAN**; it polls again once DMAN stops.
- Optional vSID bridge data, tag tokens, rules, and Runtime Menu controls
- Optional Ramp Agent stand and stand remark tag values through the plug-in bridge
- Settings can highlight the selected arrival's RampAgent stand label on both AVISO views and automatically set an arrival to **No Status** after parking at its stand.
- Airport-scoped inset presets and independent active-profile selection for each ASR
- Atomic configuration saves, Revert, bundled-default recovery, diagnostics, and verified-update support

PDC **NEXT FREQ** is selected from connected positions at the flight plan's departure airport, independently of the issuing station or selected AVISO airport. For example, a clearance issued by LFPG approach for a flight departing LFPO selects the lowest staffed LFPO position. The field remains editable; if no departure frequency can be identified, enter it before sending. An unrelated issuing/coordinated station is never substituted automatically.

## Smart Ground at LFPG

Enable Smart Ground for the current EuroScope session with `.smr sg on`. Right-click a correlated callsign at LFPG to open the aircraft menu. **Assume / Handoff...** opens EuroScope's native menu. When Smart Ground is off or no aircraft action is available, right-click opens the native menu directly.

| Action | Aircraft menu |
| --- | --- |
| Choose a departure holding point | **Holding point...** |
| Set or replace the aircraft's single stop | **Set stop...** or **Change stop...**, then enter a name such as `MIDDLE 2` |
| Continue beyond the stop | **Release MIDDLE 2** for this example |
| Change the remaining taxiways | **Edit route...** accepts one optional `STOP` followed by a point name |
| Prepare a message for a text pilot | **Taxi text...** lists compatible aliases with a preview |
| Correct a change | **Undo**, **Redo** or **Reset route** when available |
| Check an unavailable route | **Why no route?** displays the reason when known |

**Taxi text...** reads the configured EuroScope alias file. Choose `.tv` or `.tvf` for the remaining taxiways, `.thp` or `.thpf` for a departure with a known runway, or `.tts`, `.ttg`, `.ttsf` or `.ttgf` for an arrival with a known stand. With a STOP, only the via aliases are offered and the message ends with a hold instruction. A stale or ambiguous position prevents drafting. The draft is appended to NeoChat's primary frequency input or placed in EuroScope's empty command line. Review the recipient, route and any existing text before pressing Enter.

On the AVISO, select an aircraft and right-click near a holding point to set or replace its stop. The solid line ends at the stop and the dashed line shows the planned continuation. Prediction ends at the stop until release. Drag a route handle to another intersection to change the path. Press Escape to cancel the drag. Double-click empty map space to hide the route.

The read-only **Route** list item fits 15 characters. `!MID2` indicates MIDDLE 2 and `>T9` indicates the departure holding point. A second STOP in a manual edit is rejected without changing the route. Removing STOP from the sequence releases the instruction.

**REVIEW** means the existing instructions need checking after a context change. Use **Review route...** or **Reset route**. Disregarding **OFF TRACK** leaves **STOP PASSED** monitoring active.

### Operating conditions and route availability

Use `.smr sg status` to check the session settings and any load error. Set conditions manually when operations change. The visibility of AVISO layers has no effect on routing.

| Condition | Session default | Alternative |
| --- | --- | --- |
| Taxiway axes | `.smr sg axes single` | `.smr sg axes dual` |
| SW1–SW4 deicing area | `.smr sg sw free` | `.smr sg sw occupied` |

Changes revalidate active routes. Disabling Smart Ground resets both settings. A holding point marked **PPR** requires explicit selection. **Manual only** means the tag can show the point but Smart Ground has no compatible runway access for it.

The LFPG dataset maps 442 of 492 distinct stand labels. An arrival requires an assigned stand. A departure can start from an unambiguous stand or a confirmed taxi direction. During pushback the engine waits for a reliable forward direction before rebuilding the route from the aircraft's position. Check the aircraft menu if the position is ambiguous, a restriction blocks the path or an instruction needs review.

### Testing LFPG changes

Run `node vSMR/tests/test-smart-ground-airac.js --aviso path/to/LFPG.geojson` before replacing the bundled AVISO. The check compares the proposed cycle with the current one and verifies both copies of the routing data. Review changes to stand labels and any reported taxiway offsets. Missing or displaced operational labels can block the check.

For the six local reference recordings, build the Release tests, run `npm ci` in `smart-ground` and use `vSMR/tests/run_tests.ps1 -ReplayDirectory <folder>` from the repository root. You can also set `VSMR_REPLAY_DIRECTORY` and specify the Python interpreter with `-PythonPath`. The replay runner removes its temporary files after validation. The recordings test tracking and routing consistency. They contain no verified taxi clearances or collision labels.

## Control Center tools in 2.1

- Press **Ctrl+F** to find a setting. Use the arrow keys and **Enter** to open a result. Opening a result never runs an action.
- Use the sidebar arrows or **Ctrl+Z** and **Ctrl+Y** to undo and redo edits in the current workspace. Text fields retain their own editing shortcuts. Reloading or switching sources starts a new history.
- **Display > Tags** previews normal and detailed labels using sample values. **Display > Rules > Test rules** evaluates the current rules against a simulated flight. The preview approximates the radar font and layout. The simulator does not send commands to EuroScope.
- **Settings > Data files > Sources** shows the map in use for the active airport. Choose automatic updates with a bundled fallback, the bundled map, or a personal map loaded from the computer or GitHub.
- **Import settings** and **Export settings** work with managed personal settings. Review the sections before merging. Imported values take precedence, including entire lists. Unrelated settings and local map files stay in place. To reverse a merge, use **Restore backup**. A settings export may contain personal profile names and custom text.
- **Export diagnostics** writes a local JSON report with version, airport, connection status, settings health and rendering statistics. It excludes paths, credentials, flight data and message contents. Review it before sharing.

## 2.0.0 behavior and compatibility

- **Resolution:** Settings offers 1080p (100%), 2K (133%), and 4K (200%). These scale AVISO labels/lines and aircraft icons, trails, tag spacing, and hit-area padding in the main view and radar insets. The configured tag font size is always its literal screen-pixel size, including at 4K. These presets do not resize the Control Center, Runtime Menu, inset controls, or weather/timer panels, and do not change geographic positions or radar zoom.
- **Interface theme:** Night/Day UI colors are independent of the AVISO palette and also affect Timer and METAR insets. Dark/Light palettes are available in the current bundled maps; Real is available for LFBO, LFLL, LFML, LFMN, LFPG, LFPO, and LFSB. Other maps may offer different palettes.
- **Target presentation:** Tag label font size is edited in pixels (6-72) instead of preset numbers 1-5. Diamond trails use more closely spaced samples while preserving the selected point count. METAR shows a prominent QNH strip and an inward-fading wind-from indicator. PDC and message composers distinguish editable light-grey fields from dark read-only fields; X uses the Cancel action.
- **ASR profiles:** Each radar screen keeps its own active profile. Profile definitions and the profiles-file source remain shared; save the ASR to retain its selection.
- **CDM:** The Runtime Menu's CDM button, below vSID/PDC, shows each configured airport's Master status: red for unassigned, purple for another controller, green for you and yellow while awaiting confirmation. Click an airport for Master/Slave; right-click for its floating capacity/BMI panel. ATFCM and capacity/BMI buttons open the CDM plugin's draggable panels, with their existing filters and capacity actions. Original panel toggles the separate CDM airport grid. Airport-panel support requires the companion CDM build with bridge schema 1.2; older CDM builds still supply aircraft timing tags. Floating CDM panels open in the primary EuroScope instance; Master/Slave actions also work through Proxy. The retired vACDM Auto/reminder workflow remains removed.
- **Stand data:** `uk_stand` and `remark` come from Ramp Agent through EuroScope Plugin Bridge, not flight strip annotations 3 and 4. Missing providers leave their related values unavailable without disabling the rest of vSMR.
- **Configuration recovery** ? In Control Center Settings, use Restore backup to select a dated snapshot of managed settings. Revert discards pending edits. Bundled defaults resets profiles and the active airport map. External files are excluded from full resets and snapshot restores.
- **Sound and status** ? Settings lets you play the timer alarm and PDC notification independently. The same panel shows current PDC, vSID and CDM status. A successful playback request still depends on the selected Windows audio device and volume.

The current converter-supplied AVISO set contains **160 maps** in [`vSMR/data/AVISO/`](vSMR/data/AVISO/), replacing the previous 192-map set. Maps absent from the replacement set are no longer bundled. LFPG includes restored **East Arrows** and **West Arrows** groups. Those map groups are separate from the vSID configuration controls below.

## Requirements

- Windows with 32-bit EuroScope
- [Microsoft Visual C++ 2015-2022 Redistributable (x86)](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist)
- [Microsoft Edge WebView2 Evergreen Runtime (x86)](https://developer.microsoft.com/en-us/microsoft-edge/webview2/#download-section)
- The complete matching release package: `vSMR.dll` and `vSMR_Data\`

The optional vSID, Ramp Agent, and CDM interfaces require [EuroScope Plugin Bridge](https://github.com/AlexisBalzano/Euroscope-Plugin-Bridge), plus a bridge-enabled [vSID](https://github.com/AlexisBalzano/vSID), [Ramp Agent](https://github.com/AlexisBalzano/EuroscopeRampAgent), or [CDM](https://github.com/IWantPizzaa/CDM) build. Stand and stand remark tag values come only from Ramp Agent through the bridge. Load them separately through EuroScope's plug-in settings; vSMR deliberately does not bundle or load their DLLs. The consumed fields are listed in [EuroScope Plugin Bridge data](https://github.com/IWantPizzaa/vSMR/wiki/Integrations).

**Highlight selected arrival stand** follows EuroScope's selection, including selection from a list, and recolors only the matching airport's gate/stand text. **Reset arrival status at stand** uses RampAgent's stand coordinates and radii, fetched in the background and cached under `UserData/StandZones`. It requires three fresh position reports spanning at least ten seconds at 0–1 kt inside the assigned stand; without an assignment, a known stand zone is used. Passing a gate or pausing a replay does not confirm parking. Only arrival flight plans are reset, including a leftover DEPA from the departure airport. Startup/push choices and aircraft tracked by another controller are left alone. Both options are enabled by default and saved in EuroScope's vSMR settings. Scratchpad text and real assigned speeds are preserved.

[Paris configuration](https://github.com/IWantPizzaa/vSMR/wiki/Paris-vSID-Configuration): vSMR reads the generic `rules`, `areas` and `autoconfig` fields published by current bridge-enabled vSID builds. LFPG/LFPO/LFPB Linked/Unlinked sets `OPPOSING` explicitly; LFPN/LFPV/LFPT WL/EL/IPGW/IPOW selects the four regional rules atomically; LFOB uses CDG West/East to set its `PGEAST` rule. Buttons reflect the actual published values and remain unavailable when their required rules are absent. LFPG's taxi-area controls stay independent of Linked/Unlinked.

Runway-driven **Auto configuration belongs to vSID**: the popup reflects its Auto/manual/error status without changing EuroScope's active airports or runways. A manual rule selection can suspend vSID's automatic configuration for that airport; **Resume auto config** releases that airport's override when automation is enabled. This is separate from vSID's automatic SID assignment, whose former **Auto mode** button remains removed. Older companion builds retain their legacy controls.

For the LFPG configuration with NORTH and SOUTH areas, **Minimum Taxiing** sends `.vsid area LFPG OFF`, then `.vsid area LFPG NORTH`, then `.vsid area LFPG SOUTH`, waiting for each command to be consumed. Resetting first makes repeated clicks enable both areas instead of toggling them off. **Ground Crossing** sends `.vsid area LFPG OFF`. These change no rules. An ambiguous or failed submission stops the sequence without retrying a toggle; inspect vSID's area status before continuing. The generic `areas` snapshot (or legacy `lfpg_taxi` field) drives the taxi-row highlight; mixed/unknown states do not select either button. Older providers without live areas use the **last completed command sequence**, reset on reload/disconnect. NORTH/SOUTH are geographic areas, not alternate names for the modes.

With generic snapshots, Linked/Unlinked sends `.vsid rules ICAO OPPOSING=off` or `OPPOSING=on`. Repeated clicks are explicit assignments, not toggles. Legacy LFPG providers still use `.vsid rule LFPG opposing`: clicking the already published state does nothing; without published status, either button toggles and neither is highlighted. Changing link state never changes the taxi command, and area commands never change the link selection. No installed vSID DLL or configuration files are modified by these UI actions.

vSMR is a EuroScope plug-in, not a standalone application. WebView2 hosts the local Control Center; internet access is needed for online integrations, updates, and GitHub data imports.

## Install or upgrade

1. Choose a published release and download its complete `vSMR-<version>.zip` from [GitHub Releases](https://github.com/IWantPizzaa/vSMR/releases). A development version in this README does not imply its package has been published.
2. Close EuroScope and back up your existing installation, profiles, custom AVISO maps, and ASRs.
3. For a fresh installation, extract the complete matching package into an empty plug-in folder, keeping `vSMR.dll` beside `vSMR_Data\`. For an upgrade, extract it to a separate temporary folder and run its `vSMR_Data\Tools\install_vsmr.ps1 -DestinationDirectory "<existing plug-in folder>"`; this preserves user configuration and creates a rollback backup. Do not extract over edited legacy profiles or mix loader/runtime files from different packages.
4. Start EuroScope and load `vSMR.dll` through its plug-in settings. Load any optional bridge/provider plug-ins separately.

Detailed procedures are maintained in the Wiki:

- [Installation and upgrades](https://github.com/IWantPizzaa/vSMR/wiki/Installing-and-Updating)
- [First-time setup and verification](https://github.com/IWantPizzaa/vSMR/wiki/Installing-and-Updating#install-or-upgrade)
- [Backup and rollback](https://github.com/IWantPizzaa/vSMR/wiki/Installing-and-Updating#backup-rollback-and-verification)
- [Automatic updates](https://github.com/IWantPizzaa/vSMR/wiki/Installing-and-Updating#updates-and-custom-data)

## First run

### Updater compatibility and custom data

The development updater uses a per-file `version.json` feed on the repository's `update-feed` branch: `stable/version.json`, or `beta/version.json` when Beta mode is enabled. File downloads use `raw.githubusercontent.com` URLs pinned to the manifest's immutable Git commit. Only missing or changed managed files are downloaded, with size and SHA-256 validation before installation. A push to `dev` or `main` does **not** publish an update feed.

At every EuroScope plug-in startup, the loader also checks `vaccfr/France-Ground-Layouts` on GitHub for the latest `master/GeoJSON` snapshot. The commit and file list are checked through GitHub's API; changed ICAO GeoJSON files are fetched from URLs pinned to that commit and verified against their Git blob hashes before a new snapshot becomes active. Snapshots live under `Cache/AVISO`, separately from the vSMR release feed. A network or validation failure retains the last complete snapshot, then falls back to bundled AVISO files when no snapshot exists. Manual local or GitHub AVISO selections take priority and are never replaced by this check. Active sessions keep their loaded map; another session can publish a new immutable snapshot without changing it. The release feed no longer publishes AVISO GeoJSON files; the installer retains bundled offline fallbacks.

Updates are staged separately from the working installation and applied before the runtime is loaded. A transaction journal and backups support recovery after a failed or interrupted installation; the local `vSMR_Data/version.json` is committed last. Loader DLL changes use a small external apply helper after EuroScope releases the installation. Do not delete `.update` staging/recovery data while an update is pending; complete-package installation and manual backup restoration refuse an unfinished transaction. SHA-256 checks integrity against the manifest; HTTPS and control of the fixed GitHub repository remain the trust boundary, not independent publisher authentication.

The portable build reads official defaults from `vSMR_Data/default.json` and creates `UserData/config.json` on first use. A clean installation starts with `{}`. This file contains personal overrides only. Neither the ZIP nor the update feed includes a user configuration file. Objects merge recursively, override arrays replace complete default arrays, and a supported explicit `null` is different from a missing key. Resetting a setting to its default removes that override. Profiles use stable internal IDs, independently of editable display names. New default keys become available without rewriting user settings; only structural schema changes need a runtime migration.

Keep the plug-in directory writable. Copy the whole folder when moving a portable installation. Back up `UserData`, your ASRs and any external profiles or maps before upgrading. Existing EuroScope settings remain available as a fallback. Manual group visibility, the selected palette and the active profile ID are recorded per airport under `airports` when you change them in the managed configuration. Automatic runway visibility follows live runway activity.

The first successful migration imports existing settings from the previous root `config.json` or the legacy `vSMR_Data/config.json`. A verified snapshot protects the imported preferences before the old file is archived. Updater and Control Center preferences move into `UserData` when available. Shared legacy preferences remain available to other installations. Generated data lives under `Cache` and diagnostics under `Logs`. Leave pending update files in place. The installer retains two verified rollback backups and preserves unrecognized or edited archives.

The installer keeps the release manifest, checksums, AVISO inventory, update policy and installation record under `vSMR_Data/System`. The runtime keeps migration flags in `System/migration.json` there. Keep these files for verification, map protection and rollback. Backup records belong inside their backup directories. Stray records from older installations move to `Backups/Legacy`.

The runtime keeps up to five verified snapshots in `Backups/Config`, including the current version. The restore list excludes duplicates and the current file. A missing or empty configuration can be restored automatically. If a configuration is malformed, normal saves are disabled. An explicit restore preserves the damaged file separately and checks that no other process has edited it. This restores managed preferences, including profiles and AVISO overrides. The updater, EuroScope ASRs, external maps and plug-in binaries are independent.

Existing profile files are imported conservatively, preserving customized profiles and using matching old defaults when available. Official AVISO geometry is replaceable; user styles/group properties are stored separately, keyed by stable object IDs. When a legacy map cannot be safely compared with a trusted baseline, a user-owned copy is preserved instead of guessing which geometry was customized. External profile/map paths remain user-owned. Keep backups and review migrated profiles/maps before operational use.

**Moving from 2.0.8 to 2.0.9 or 2.1.0** requires loader 1.4.0 for the new settings locations. Loader 1.3.0 stages the change during startup. Close all EuroScope sessions using the installation so the helper can replace the loader and runtime together, then reopen EuroScope. If the helper cannot run, use the full package installer with EuroScope closed. Later compatible runtime updates can activate at startup with the same loader. The runtime ABI remains 1.

### Initial configuration

1. Open an SMR radar screen and select the four-letter active-airport ICAO from the Runtime Menu. Right-click the ICAO field to access the five most recent airports for that screen's session.
2. Select a profile and display mode.
3. Open the Control Center with the Runtime Menu or `.smr`.
4. Verify the Profiles and AVISO paths in Settings.
5. Choose an available AVISO palette, review group visibility, and select a rendering resolution in Settings if needed.
6. Verify that RIMCAS reflects the active airport's selected EuroScope runways, then configure alert behavior and any closed-runway state.
7. Arrange the required insets and save an airport preset if needed.
8. Run `.smr diagnostics` and confirm the expected version and data sources.

Bundled operational data is a starting point and must be checked for the local airport and controlling position.

### Runway-driven AVISO group visibility

Add `runway_group_visibility` to your existing `UserData/config.json`, keeping existing sections such as `profiles` and `aviso`. Bundled rules live in replaceable `default.json`, so put customizations in `config.json` to preserve them across updates. Close the Control Center before editing externally.

For example, show LFPG's West Arrows based on **LFPO departure runways 06 or 07**:

```json
{
  "schema_version": 1,
  "runway_group_visibility": {
    "LFPG": {
      "ground-layout-west": {
        "enabled": true,
        "airport": "LFPO",
        "operation": "departure",
        "runways": ["06", "07"],
        "exclude_runways": [],
        "match": "any",
        "visible_when_matched": true,
        "visible_when_unmatched": false
      }
    }
  }
}
```

The outer airport (`LFPG`) identifies the AVISO being displayed. The next key is an **existing group ID**, not its displayed name; find IDs in the map's `vsmr_groups` array. `airport` identifies the airport to monitor, which must have runway data in EuroScope's active sector. The operational selection is read independently of the sector used for the view's geometry. It does not need to be the selected vSMR airport. Rules affect the main AVISO and its insets, including CoFrance.

| Field | Meaning |
| --- | --- |
| `enabled` | Defaults to `true`. Set to `false` to return this group to manual control. |
| `airport` | Required source airport ICAO. |
| `operation` | `either` (default), `arrival`, or `departure`, using EuroScope's actual runway selections. |
| `runways` | Required nonempty list. `26` matches 26/26L/26C/26R; `26L` matches only 26L. |
| `exclude_runways` | Optional list; any active matching runway blocks the rule. Uses the same operation filter. |
| `match` | `any` (default): at least one requested runway; `all`: every requested runway. Other active runways are allowed unless excluded. |
| `visible_when_matched` | Defaults to `true`. |
| `visible_when_unmatched` | Defaults to `false`, including when the source airport is unavailable or no runway is selected. |

Objects merge by airport and group ID; runway arrays replace inherited arrays. Use `"exclude_runways": []` to clear bundled exclusions when changing a rule. Unknown fields or invalid values cause that group's rule to be ignored and logged. Rules never create groups. You can manually show or hide a group even with its rule enabled: your choice remains until that rule's source airport changes its ARR/DEP runway selection, or the rule itself changes. A change within the same direction (for example 26L to 27R) also reapplies the rule; changes at unrelated airports and unrelated profile saves do not. Loading a different map or reopening the view applies the rules afresh. Disable a rule for permanent manual control. JSON edits and runway changes are picked up automatically while the radar refreshes; neither EuroScope runway selections nor saved user settings are rewritten.

LFPG defaults show East Arrows (`ground-layout-east`) for 08/09 and West Arrows (`ground-layout-west`) for 26/27, considering both arrivals and departures. No active direction or mixed east/west directions hides both. Each rule is independent: overriding West does not change East. To disable both defaults, merge this into your configuration:

```json
"runway_group_visibility": {
  "LFPG": {
    "ground-layout-east": { "enabled": false },
    "ground-layout-west": { "enabled": false }
  }
}
```

This only controls map-group visibility; it does not select vSID rules or configurations. Changed rule decisions are recorded as `AVISO runway visibility` diagnostics, including the source airport and observed ARR/DEP runways. Use `.smr diagnostics` after reproducing a problem to export the recent diagnostic messages, or `.smr log normal` to enable file logging before changing runways.

## AVISO appearance

In the shared AVISO toolbar, **Apply to all terrains** explicitly stores only geometry/text/background settings differing from the current airport's defaults in one `config.json` entry, `aviso_display_defaults`. It applies to open and future airports without copying coordinates, airport labels, features or groups. Ordinary local edits and palette switches do not change this shared entry or other views. For matching fields, the last action wins: a global application supersedes older local edits, and a later local edit overrides the shared value until that field is applied globally again. Other local customizations are preserved. Imported custom files receive matching shared styles without being rewritten; subsequent local saves retain their own appearance until the next global application. Applying **Real** selects each airport's own Real theme, or Light when unavailable, without copying another airport's Real colors; edited non-color geometry/text settings still apply. When Real is unavailable, the map displays Light and remembers the requested palette for that airport. Returning shared settings to defaults removes stale overrides for that palette.

The Geometry **Background** entry provides an opacity slider per Dark/Light/Real palette. Existing maps remain fully opaque unless configured otherwise; Reset restores the bundled opacity (100% when omitted). Map-surface geometry has its own opacity controls.

## Profile Rules

Control Center > Profiles > Rules supports nested **All**, **Any** and **Not** groups, exact value lists, text comparisons and numeric ranges. Flight fields include SID, departure/arrival runway, scratchpad, holding point, callsign, origin/destination, aircraft type, wake, status, clearance, released, speed (knots) and flight level (hundreds of feet). CDM time conditions use **now minus the event time**, in minutes: -5 means five minutes before TOBT, +5 means five minutes after. They use UTC timestamps, not the displayed HHMM string.

Each rule can apply several visual effects: aircraft color, tag background/text, or an individual tag field's color, background, bold or dim blinking. Rules never change flight plans or aircraft status. Rules run in list order; later matches override earlier effects on the same property. **Stop processing** stops the remaining rules after a match. Existing display-mode filters and safety alerts remain independent.

Tag detail scopes apply strictly to new tag effects; a new rule's aircraft icon color is shared across normal/detailed tags and viewports. Field text colors override the whole-tag text color. Existing legacy rules retain their normal-tag styling fallback for detailed tags and their normal-tag icon scope.

For new typed conditions, missing values do not satisfy equality, inequality, list exclusion or numeric comparisons; negating an unavailable comparison remains unavailable. Use **Missing** explicitly. Lists match complete values; use **Starts with** for prefixes. Legacy rules keep their original matching semantics, including their handling of missing data, and appear as legacy conditions until explicitly replaced.

Example version-2 rule: between TOBT -5/+5 minutes, SID in a specified list **and** departure runway in a specified list:

```json
{
  "name": "Departure ready window",
  "enabled": true,
  "tag_type": "departure",
  "detail": "any",
  "when": {
    "all": [
      { "field": "cdm.tobt", "op": "between", "min": -5, "max": 5 },
      { "field": "flight.sid", "op": "in", "values": ["OPALE6B", "OPALE6G"] },
      { "field": "flight.deprwy", "op": "in", "values": ["26R", "27L"] }
    ]
  },
  "effects": [
    { "type": "target_color", "color": { "r": 0, "g": 200, "b": 160, "a": 255 } },
    { "type": "field_bold", "field": "callsign", "value": true }
  ]
}
```

Rules live under the profile's `rules: { "version": 2, "items": [...] }` section. The editor validates conditions and effects before saving; invalid imported rules cannot broaden into unconditional matches. Limits are 256 rules, 128 condition nodes and eight levels per rule, 128 list values per condition and 32 effects per rule. Missing CDM/vSID data cannot trigger their numeric/value conditions.

## Documentation

| Topic | Wiki page |
| --- | --- |
| Runtime Menu and Control Center | [Control Center](https://github.com/IWantPizzaa/vSMR/wiki/Control-Center) |
| Profiles, modes, tags, colors, and rules | [Profiles and Display](https://github.com/IWantPizzaa/vSMR/wiki/Control-Center-Display) |
| AVISO maps, palettes, groups, and editing | [AVISO](https://github.com/IWantPizzaa/vSMR/wiki/Control-Center-AVISO) |
| RIMCAS alerts | [RIMCAS](https://github.com/IWantPizzaa/vSMR/wiki/RIMCAS) |
| Native inset windows | [Insets](https://github.com/IWantPizzaa/vSMR/wiki/Insets) |
| CDM bridge data and manual PDC/messages | [Datalink](https://github.com/IWantPizzaa/vSMR/wiki/Datalink), [current bridge fields](https://github.com/IWantPizzaa/vSMR/wiki/Integrations) |
| Optional providers and bridge setup | [Integrations](https://github.com/IWantPizzaa/vSMR/wiki/Integrations) |
| Manual Paris vSID configuration | [Paris configuration](https://github.com/IWantPizzaa/vSMR/wiki/Paris-vSID-Configuration) |
| Commands, logs, and problem reports | [Troubleshooting](https://github.com/IWantPizzaa/vSMR/wiki/Commands-and-Troubleshooting) |
| Source builds and release packaging | [Development](https://github.com/IWantPizzaa/vSMR/wiki/Development-and-Releases) |

### RDF departure-list indication

With TrackAudio running, vSMR provides an optional EuroScope list item **RDF**, including when `.smr rdf off` hides the map overlay. In the departure-list column setup, select the vSMR **RDF** item, set the width to **2**, and bind its left-click action to vSMR **RDF reset**. vSMR does not rewrite your EuroScope list layout or mouse bindings.

`TX` blinks yellow/grey for each ground aircraft heard transmitting on a frequency open for reception in the current EuroScope instance (`RCV TXT` or `RCV VOICE`). The same per-instance filter applies to native RDF rings, including in Proxy views: an instance without the frequency open shows neither indication for that call. Simultaneous eligible speakers are tracked independently. `TX` stays pending after the call ends until clicked, so brief calls are not lost between refreshes. Reset acknowledges only the selected aircraft in the local TrackAudio session, without changing its flight plan or a live RDF ring. A new eligible transmission activates it again; duplicate events during the same call do not undo a reset. Ground filtering follows vSMR's departure-tag speed threshold (reported ground speed at most 50 kt); an uncorrelated aircraft has no indication. Aircraft disconnect/takeoff clear pending indications; temporarily missing radar data in a Proxy view does not. Disabling Native RDF only hides the map overlay: list detection, blinking and reset remain active, even when starting with the overlay off. A TrackAudio reconnect clears live rings but preserves known ground calls awaiting acknowledgement.

### Two EuroScope instances through Proxy

Use the same vSMR build in both instances, on the same computer and Windows session. Connect the primary directly and the secondary through EuroScope Proxy under the same controller callsign. vSID, CDM, Ramp Agent and EuroScopeBridge may be loaded only in the primary: vSMR relays the supported fields locally, without exposing API pointers, passwords or arbitrary command strings.

| State | Behavior between instances |
| --- | --- |
| Timers | Shared start/reset/deadlines; one expiration alarm; survive closing one participant while the other remains connected. |
| RDF | One TrackAudio receiver with takeover on exit; each instance filters TX/rings by its own open RX frequencies. Reset state is synchronized, while overlay visibility remains local. |
| Companion fields and Rules | vSID/CDM/Ramp snapshots relayed from the primary; updates reach the secondary on its next timer tick. vSID buttons send validated actions to the primary, never the secondary command line. |
| PDC | Primary connection/status flags displayed in both instances. The PINEDE connection, key, polling and sending stay in the primary; the secondary shows **Primary** with write controls disabled. No automatic takeover/reconnection. |
| User configuration | Shared when using the same configuration/data paths. Saves are serialized and stale edits rejected; other instances reload persisted changes. Independent installation folders do not merge configurations automatically. |
| ASR, airport selection, layouts, zoom, manual display choices | Remain per view. Explicit Apply to all terrains is persisted and propagated through shared configuration. |
| Ground status, HP, scratchpad, SID, runway, flight plans | Use EuroScope's normal Proxy transport and permissions; vSMR adds no new synchronization markers to flight plans. Active runways continue to come from EuroScope's committed operational sector. |

Companion snapshots are bounded and discarded when the primary exits or stops publishing for five seconds. A failed/unconfirmed vSID action is reported, never automatically replayed; verify its resulting state before clicking again. Close **both** EuroScope instances before an update can replace shared application files. Use separate EuroScope `.prf`/settings/ASR files if you want independent host layouts: vSMR cannot arbitrate EuroScope's own profile saves.

Before releasing a Proxy change, test in two actual EuroScope instances: start/reset/expire a timer from either view; reset simultaneous RDF calls with one overlay off; change vSID configuration from the secondary and observe CDM-driven tags/rules in both; edit HP/status/runways; save competing configuration edits; close/reopen each instance and reconnect. Native regression tests exercise real child processes and the production bridge consumers, but do not replace this EuroScope/companion-plugin end-to-end check.

## Useful commands

| Command | Purpose |
| --- | --- |
| `.smr` | Open the Control Center |
| `.smr diagnostics` | Write a bounded diagnostic report |
| `.smr reload` | Reload runtime configuration/data for open radar screens |
| `.smr rdf on` / `.smr rdf off` | Enable or disable native RDF display (also in Control Center Settings) |
| `.smr log normal` / `.smr log verbose` / `.smr log off` | Set logging verbosity or disable logging |
| `.smr log status` | Show logging state and log location |

## Build and test

The `FPS-Killer` rendering changes are covered by the in-repository benchmark and regression tests.
The subsequent native zoom pipeline and geographic anchoring checks are described
in AVISO zoom rendering.

Build from the repository root with Visual Studio C++ tools, MFC support, and a Windows SDK. The build script defaults to MSVC toolset `v145` and `Release | Win32`; it rebuilds the solution and runs native and browser regressions. Microsoft Edge is required for the browser tests.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\vSMR\tools\build_project.ps1
```

After building the native test executable, run the regression suite independently with:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\vSMR\tests\run_tests.ps1
```

Release-input checks enforce matching 2.1.0 versions, the reviewed hashes of all 161 AVISO files (including the separate LFPO_Work variant), and an update policy that never deletes a bundled airport. The hash manifest records the committed geometries, including LFPG's Real palette and its independently controlled groups.

Publishable artifacts require a clean source commit and passing release checks. Signing is optional; configuring a signing certificate/pin or `-RequireSignature` enforces signed binaries and the matching detached update signature. The packager, binary product versions, and AppVeyor settings target 2.1.0. The loader remains at 1.4.0 and the runtime ABI remains 1. Local validation packages are not distributable releases. Publication of the GitHub release and update feed remains an explicit maintainer action.

### Per-file update feed

`vSMR/tools/build_config_defaults.ps1` generates `default.json` from the bundled profile templates and official AVISO hashes. Run it after editing those source assets; the regression suite checks that the generated file is current. Do not edit the generated file or regenerate stable profile/feature IDs during unrelated changes.

The raw feed is separate from the legacy ZIP package. The following commands stage local artifacts only; publishing remains an explicit maintainer action:

```powershell
# Rebuild/test clean source and stage only application-owned compiled assets.
powershell -NoProfile -ExecutionPolicy Bypass -File .\vSMR\tools\create_update_feed.ps1 `
  -Phase Prepare -FeedDirectory C:\release-staging\vsmr-payload

# Copy the exact staged payload/ tree and prepared-feed.json into a separate
# update-feed branch checkout at C:\release-worktrees\vsmr-update-feed.
# Commit only payload/ there, without stale files from a previous release.
# Use a .gitattributes entry "payload/** -text" to prevent byte conversion.
# Retain prepared-feed.json locally; it is not a published application file.

# Verify that the recorded commit contains exactly those payload bytes,
# then create beta/version.json (stable/version.json for a stable version).
powershell -NoProfile -ExecutionPolicy Bypass -File .\vSMR\tools\create_update_feed.ps1 `
  -Phase Manifest -FeedDirectory C:\release-worktrees\vsmr-update-feed `
  -ContentCommit <full-40-character-payload-commit>
```

Commit/publish the payload before the channel manifest. The manifest contains `schema`, `version`, `content_commit`, `minimum_loader_version`, `runtime_abi`, and a `files` object mapping install-relative paths to `{ "sha256": "...", "size": 123 }`. No file URLs or user paths are supplied by the manifest. `config.json`, legacy editable profile files, custom maps, user data, symbols and local updater state are excluded. The generator checks real Win32 binary headers, exact hashes/sizes, and immutable Git blob contents. `-ValidationOnly -SkipBuild` stages an existing build for local tests; its manifest is deliberately named `version.validation-only.json` and cannot be promoted silently to the public feed.

### File naming

Use descriptive **English** names for every new project file. Use ASCII letters and digits, lowercase extensions and the separators shown below. Avoid spaces, personal names, and suffixes such as `final`, `copy` or `v2`. Git records revisions. Keep established aviation identifiers and the spelling of `vSMR`.

| File family | Convention | Examples |
| --- | --- | --- |
| C++, C#, resources, shaders and MSBuild properties | PascalCase, with dots between an owner and its components | `RadarScreen.AvisoGroups.cpp`, `ResourceIds.h`, `AvisoGlyph.hlsl` |
| Visual Studio projects, solutions and exports | vSMR prefix and PascalCase component | `vSMR.sln`, `vSMR.Tests.vcxproj`, `vSMRLoader.vcxproj.filters` |
| JavaScript, CSS and HTML | lowercase kebab-case | `app-bundle.js`, `index.html` |
| Scripts, source JSON, audio, cursors and other project files | lowercase snake_case | `install_vsmr.ps1`, `holding_points.json`, `timer_alarm.wav` |
| AVISO maps | uppercase ICAO code with an optional English variant | `LFPG.geojson`, `LFPO_Work.geojson` |
| Aircraft icons | lowercase aircraft identifier | `a320.png` |
| Benchmark output | snake_case, optional uppercase ICAO prefix for images, ISO dates for dated reports | `hardware_measurements.csv`, `LFPG_whole_dark_native.png`, `2026-10-12.csv` |
| Repository metadata | standard tool and document names | `.gitignore`, `README.md`, `CHANGELOG.md`, `LICENSE` |

Use lowercase snake_case for new settings and installed metadata, including `aviso_inventory.json` and `release_metadata.json`. Keep existing public DLL names, ZIP manifests, update journals and installed asset names compatible with older loaders. [DistributionAssets.props](vSMR/DistributionAssets.props) maps source names to the installed names required by older loaders. A change to a public path requires a migration and a compatibility test. Preserve third-party names, legal notices and user-selected filenames.

Run `vSMR/tests/test_file_naming.ps1` before committing. It checks tracked and untracked project files, including new extensions. Review English wording manually. When renaming a file, update its references, project entries, generators and tests together.

### Generated files and cleanup

Build outputs (`Release/`, `Debug/`, `bin/`, `obj/`), `.vs/`, `.tmp/`, `artifacts/` and Python caches are not source files. Retain any release packages or private symbols you still need outside the checkout before removing generated outputs. Close Visual Studio and EuroScope first, and remove temporary Git worktrees with `git worktree remove` rather than deleting their directories directly. Keep `vSMR/data/`, generated web bundles and `default.json`: these are tracked application inputs validated by the build.

`vSMR/tools/build_project.ps1` rebuilds Release/Win32 and runs the native and browser regression suites. The installer, migration helpers and legacy updater recovery code remain necessary for existing installations; they are not disposable build artifacts.

### CoFrance insets

AVISO inset label visibility uses `r = min(1, inset drawable diagonal / host drawable diagonal)` and evaluates zoom visibility at `visible ground diagonal / r`. Text and halos retain their normal configured size; resizing does not shrink them. Existing GeoJSON visibility settings remain authoritative; labels without a zoom restriction remain unrestricted. The dimensions exclude title bars/chat and do not depend on raster overscan or a fixed screen resolution. Changes to visibility invalidate label caches. This applies equally to native vSMR and CoFrance insets; aircraft tags, UI controls and the main AVISO labels are unchanged.

vSMR also attaches to the geo-referenced `CoFrance radar display` type. CoFrance continues to own the main radar; vSMR draws its AVISO, SRW, METAR and timer insets plus their existing runtime controls. Other third-party and standard EuroScope views are not opted in.

Load vSMR together with CoFrance, then reopen a CoFrance ASR (an already-open screen must be recreated). The vSMR rail starts expanded on a new CoFrance view: select the airport, then open **Insets** and enable the desired windows. `.smr insets` expands and recenters the rail on all attached CoFrance views and reports received refresh phases and radar bounds; if no view is attached, it reports that explicitly. `.smr editor` opens the Control Center. Saving the ASR stores vSMR's inset state in its own plugin namespace. Keep a backup/test copy of the ASR and test disconnected from VATSIM first.

The adapter skips the main vSMR map, targets, tags, RDF and RIMCAS panels. AVISO presets cannot recenter the CoFrance map, and linked main/inset movement is unavailable on this host. The shared vSMR profiles and maps remain available to the insets. Custom displays with `DisplayTypeNeedRadarContent:0` use EuroScope's before-TAG phase rather than depending on native TAG/list phases; hosts enabling native radar content use the after-lists phase. If the rail is missing, enable `.smr log normal`, reopen the ASR, run `.smr insets`, and export `.smr diagnostics`. This feature is integrated in `dev` for the upcoming release; integration does not publish a release or update feed.

## License

vSMR source code is licensed under the [GNU General Public License v3.0](LICENSE). Bundled dependencies and data assets retain their own terms; notices are under `vSMR/data/Licenses/`. Aircraft silhouettes from VATSIM Radar are separately attributed under CC BY-NC 4.0, not GPL.

AVISO group folders: in Control Center > Groups, set the optional Folder field on each group (for example LVP). Groups sharing a folder appear under `Folder >` in the native Groups menu; hover opens the adjacent submenu. Leave Folder empty to keep a group at the root. Each child keeps its independent visibility and runway rules. Folder assignments are saved as per-airport user overrides.

Language: add the `language` token in a tag definition or the vSMR `Language` item/function to a EuroScope list. Both use `/FR` and `/EN` in flight-plan remarks; click to change or clear the marker without altering other remarks.

Released: add the `released` token in a tag definition or the vSMR `Released` item with its `Toggle released` function to a EuroScope list. REL is green when the flight is released to ground and red otherwise; click to toggle. The flag is a `VSMRREL/HHMM` token (UTC release time) in the flight-plan remarks, shared with other controllers and DMAN. Releasing a flight with no ASRT also makes it ready through CDM (the RLD cell invokes CDM's RDY toggle); un-releasing leaves the ASRT as it is. The token is removed once the aircraft is airborne.
