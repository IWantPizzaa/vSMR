#pragma once

#include "integrations/VsidBridgeData.hpp"
#include "tags/CdmTagHelpers.hpp"
#include "tags/CompiledTagDefinition.hpp"
#include "tags/TagDataFormatting.hpp"
#include "plugin/SmartGroundListLogic.hpp"

namespace VsmrControlCenterPreview
{
	using Allocator = rapidjson::Document::AllocatorType;
	using Overrides = VsmrTagColorRules::TagColorRuleOverrides;
	using Rules = std::vector<StructuredTagColorRule>;

	// The sample is synthetic. Never read a live aircraft, the active profile,
	// the radar's definition cache or either integration's shared memory.
	inline bool MakeSample(const rapidjson::Value& input, std::time_t now, VsmrScene::Target& target)
	{
		if (!input.IsObject() || input.MemberCount() > 64) return false;
		for (auto member = input.MemberBegin(); member != input.MemberEnd(); ++member)
		{
			const auto& value = member->value;
			if (value.IsNull()) continue;
			if (value.IsInt() && value.GetInt() >= -1440 && value.GetInt() <= 1440) continue;
			if (!value.IsString() || value.GetStringLength() > 64) return false;
			// Several runtime fields are truncated by bytes (system ID, type, gate).
			for (char c : std::string_view(value.GetString(), value.GetStringLength()))
				if (c < 32 || c > 126) return false;
		}
		auto text = [&](const char* key) -> std::string {
			return input.HasMember(key) && input[key].IsString() ? input[key].GetString() : "";
		};
		auto number = [&](const char* key) {
			return input.HasMember(key) && input[key].IsInt() ? input[key].GetInt() : 0;
		};
		auto& tag = target.tag;
		tag.definitionType = text("scope");
		tag.status = text("status");
		if ((tag.definitionType != "departure" && tag.definitionType != "arrival" &&
			tag.definitionType != "uncorrelated") || tag.status.empty()) return false;
		VsmrTags::TagDataInput flight;
		flight.hasRadarTarget = true;
		flight.correlated = target.correlated = tag.definitionType != "uncorrelated";
		flight.receivedFlightPlan = flight.hasFlightPlan = target.hasFlightPlan = flight.correlated && tag.status != "nofpl";
		flight.callsign = text("callsign");
		flight.aircraftType = text("actype");
		flight.departureRunway = text("deprwy");
		flight.arrivalRunway = text("arvrwy");
		flight.sid = text("sid");
		flight.origin = text("origin");
		flight.destination = text("dest");
		flight.groundState = text("groundstatus");
		flight.holdingPoint = text("holdingpoint");
		flight.scratchpad = text("scratchpad");
		flight.language = text("language");
		flight.stand = text("uk_stand");
		flight.remark = text("remark");
		flight.squawk = text("ssr");
		if (!text("wake").empty()) flight.wake = text("wake").front();
		flight.clearance = tag.clearanceReceived = text("clearance") == "true";
		flight.released = text("released") == "true";
		flight.groundSpeed = number("gs");
		flight.flightLevel = flight.pressureAltitude = number("flightlevel") * 100;
		flight.transitionAltitude = 5000;
		auto& tokens = tag.tokens;
		VsmrTags::FormatTagData(flight, tokens);
		VsmrSmartGroundList::AddSampleTokens(tokens);
		VsmrVsid::AircraftData vsid{ text("vsid_sid"), text("vsid_rwy"), text("vsid_cfl") };
		VsmrVsid::AddTagTokens(tokens, &vsid);
		for (const auto* key : { "callsign", "sid", "deprwy", "arvrwy", "origin", "dest", "actype", "wake",
			"groundstatus", "holdingpoint", "scratchpad", "vsid_sid", "vsid_rwy", "vsid_cfl", "released", "clearance" })
			tokens[std::string("rule.") + key] = text(key);
		tokens["rule.airborne"] = tag.status.rfind("air", 0) == 0 ? "true" : "false";
		for (const auto* key : { "gs", "flightlevel" })
			tokens[std::string("rule.") + key] = input.HasMember(key) && input[key].IsInt() ? std::to_string(number(key)) : "";

		auto& pilot = target.cdmData;
		auto& bridge = pilot.bridgeData;
		pilot.tobtState = text("tobtState");
		bridge.tobtSetBy = text("tobt_set_by");
		bridge.deice = text("deice");
		bridge.flowRestriction = text("flow_restriction");
		bridge.ecfmpRestriction = text("ecfmp_restriction");
		if (!text("manual_ctot").empty()) bridge.manualCtot = text("manual_ctot") == "true";
		auto time = [&](const char* key, bool& has, std::time_t& utc, std::optional<std::int64_t>* published = nullptr) {
			has = input.HasMember(key) && input[key].IsInt();
			if (!has) return;
			utc = now - number(key) * 60;
			if (published) *published = (utc / 60) % 1440;
		};
		time("tobt", pilot.hasTobt, pilot.tobtUtc, &bridge.tobt);
		time("tsat", pilot.hasTsat, pilot.tsatUtc, &bridge.tsat);
		time("ttot", pilot.hasTtot, pilot.ttotUtc, &bridge.ttot);
		time("ctot", pilot.hasCtot, pilot.ctotUtc, &bridge.ctot);
		time("tsac", pilot.hasTsac, pilot.tsacUtc, &bridge.tsac);
		time("asrt", pilot.hasAsrt, pilot.asrtUtc, &bridge.asrt);
		time("asat", pilot.hasAsat, pilot.asatUtc, &bridge.asat);
		time("aobt", pilot.hasAobt, pilot.aobtUtc);
		time("aort", pilot.hasAort, pilot.aortUtc);
		time("atot", pilot.hasAtot, pilot.atotUtc);
		VsmrCdm::AddTagTokens(tokens, &bridge);
		return true;
	}

	inline rapidjson::Value Color(Allocator& a, int r, int g, int b, int alpha = 255)
	{
		rapidjson::Value result(rapidjson::kObjectType);
		result.AddMember("r", r, a).AddMember("g", g, a).AddMember("b", b, a).AddMember("a", alpha, a);
		return result;
	}

	inline rapidjson::Value Element(const VsmrScene::TagElement& part, const VsmrScene::Target& target,
		const Overrides& effects, Allocator& a)
	{
		rapidjson::Value item(rapidjson::kObjectType);
		item.AddMember("text", rapidjson::Value(part.text.c_str(), a), a);
		rapidjson::Value color;
		bool bold = part.bold;
		const auto& pilot = target.cdmData;
		int r = 0, g = 0, b = 0;
		if (part.token == "ready_startup" || part.token == "released")
		{
			const bool ready = part.token == "ready_startup" ? VsmrCdm::IsReadyStartup(&pilot.bridgeData) :
				target.tag.tokens.at("rule.released") == "true";
			color = ready ? Color(a, 0, 181, 27) : Color(a, 255, 0, 0);
		}
		else if (part.clearanceToken)
			color = target.tag.clearanceReceived ? Color(a, 95, 225, 120) : Color(a, 235, 70, 70);
		else if (!effects.hasTextColor && ((part.token == "tobt" && TryResolveCdmTobtTextColor(pilot, r, g, b)) ||
			(part.token == "tsat" && TryResolveCdmTsatTextColor(pilot, r, g, b))))
			color = Color(a, r, g, b);
		if (part.hasCustomColor)
			color = Color(a, part.customColor.red, part.customColor.green, part.customColor.blue);
		const auto field = effects.fieldEffects.find(part.token);
		if (field != effects.fieldEffects.end())
		{
			const auto& effect = field->second;
			if (effect.hasColor) color = Color(a, effect.colorR, effect.colorG, effect.colorB, effect.colorA);
			if (effect.hasBackground)
				item.AddMember("background", Color(a, effect.backgroundR, effect.backgroundG, effect.backgroundB, effect.backgroundA), a);
			if (effect.hasBold) bold = effect.bold;
			if (effect.hasBlink && effect.blink) item.AddMember("blink", true, a);
		}
		if (!color.IsNull()) item.AddMember("color", color, a);
		item.AddMember("bold", bold, a);
		return item;
	}

	// Each v2 rule must contain a non-empty effect list. Evaluate it at its
	// own detail to identify a match even for target-only effects. The actual
	// colors below always come from the full native pipelines.
	inline void Trace(const Rules& rules, const VsmrScene::Target& target, std::time_t now, rapidjson::Document& result)
	{
		auto& a = result.GetAllocator();
		const auto& tag = target.tag;
		rapidjson::Value matches(rapidjson::kArrayType);
		Rules single(1);
		for (unsigned i = 0; i < rules.size(); ++i)
		{
			const auto& rule = rules[i];
			if (!rule.enabled) continue;
			single[0] = rule;
			const auto effect = VsmrTagColorRules::EvaluateStructuredTagColorRules(single, tag.definitionType,
				tag.status.c_str(), rule.detail == "detailed", tag.tokens, &target.cdmData, now);
			if (effect.hasTagColor || effect.hasTextColor || effect.hasTargetColor || !effect.fieldEffects.empty())
				matches.PushBack(i, a);
		}
		result.AddMember("matches", matches, a);
	}

	inline bool Evaluate(const rapidjson::Value& payload, rapidjson::Document& result, std::string& error)
	{
		using namespace VsmrTagColorRules;
		error = "Invalid preview sample or tag definition.";
		if (!payload.IsObject() || !payload.HasMember("lines") || !payload["lines"].IsObject() ||
			!payload.HasMember("rules") || !payload["rules"].IsArray() || payload["rules"].Size() > 256 ||
			!payload.HasMember("sample")) return false;
		const std::time_t now = std::time(nullptr);
		VsmrScene::Target target;
		if (!MakeSample(payload["sample"], now, target)) return false;
		const auto& tag = target.tag;
		const auto& lines = payload["lines"];
		std::size_t total = 0;
		for (const auto* key : { "definition", "definition_detailed" })
		{
			if (!lines.HasMember(key) || !lines[key].IsArray() || lines[key].Size() > 32) return false;
			for (const auto& line : lines[key].GetArray())
			{
				if (!line.IsArray() || line.Size() > 64) return false;
				for (const auto& word : line.GetArray())
					if (!word.IsString() || word.GetStringLength() > 512 || (total += word.GetStringLength()) > 8192) return false;
			}
		}

		Rules rules;
		for (const auto& value : payload["rules"].GetArray())
		{
			rules.emplace_back();
			if (!TryParseStructuredRuleV2(value, rules.back(), &error))
			{
				error = "Rule " + std::to_string(rules.size()) + ": " + error;
				return false;
			}
		}

		error.clear();
		result.SetObject();
		auto& a = result.GetAllocator();
		rapidjson::Value labels(rapidjson::kObjectType);
		labels.AddMember(rapidjson::Value(tag.definitionType.c_str(), a), rapidjson::Value(lines, a), a);
		VsmrTags::DefinitionCache cache;
		Trace(rules, target, now, result);
		for (bool detailed : { false, true })
		{
			const auto& definition = cache.Get(labels, tag.definitionType, tag.status, detailed);
			const auto variant = VsmrTags::BuildTagVariant(definition, target, detailed);
			auto effects = EvaluateCdmColorRules(definition.cdm, &target.cdmData, now);
			MergeColorRuleOverrides(effects, EvaluateRunwayColorRules(definition.runway, tag.tokens));
			if (!detailed)
			{
				auto icon = effects;
				MergeColorRuleOverrides(icon, EvaluateStructuredTargetColorRules(rules, tag.definitionType,
					tag.status.c_str(), tag.tokens, &target.cdmData, now));
				if (icon.hasTargetColor)
					result.AddMember("icon", Color(a, icon.targetR, icon.targetG, icon.targetB, icon.targetA), a);
			}
			MergeColorRuleOverrides(effects, EvaluateStructuredTagColorRules(rules, tag.definitionType,
				tag.status.c_str(), detailed, tag.tokens, &target.cdmData, now, detailed));
			rapidjson::Value view(rapidjson::kObjectType), rows(rapidjson::kArrayType);
			if (effects.hasTagColor)
				view.AddMember("background", Color(a, effects.tagR, effects.tagG, effects.tagB, effects.tagA), a);
			if (effects.hasTextColor)
				view.AddMember("color", Color(a, effects.textR, effects.textG, effects.textB, effects.textA), a);
			for (const auto& line : variant.lines)
			{
				if (!line.visible) continue;
				rapidjson::Value row(rapidjson::kArrayType);
				for (const auto& part : line.elements)
					if (!part.text.empty()) row.PushBack(Element(part, target, effects, a), a);
				rows.PushBack(row, a);
			}
			view.AddMember("lines", rows, a);
			if (detailed) result.AddMember("detailed", view, a);
			else result.AddMember("normal", view, a);
		}
		return true;
	}
}
