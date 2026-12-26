#pragma once
#include "control_center/ControlCenterPreview.hpp"

inline bool RunControlCenterPreviewTests()
{
	rapidjson::Document input, output;
	std::string error;
	input.Parse(R"({
		"sample":{"scope":"departure","status":"taxi","callsign":"AFR123","deprwy":"26R","tobt":-5,"gs":12},
		"lines":{"definition":[["b:callsign","deprwy","ready_startup","scratchpad"]],"definition_detailed":[["holdingpoint","gs"],["sg_stop","sg_hp","sg_eta"]]},
		"rules":[
			{"detail":"normal","stop_processing":true,"when":{"all":[{"field":"cdm.tobt","op":"between","min":-5,"max":5},
				{"field":"flight.deprwy","op":"equals","value":"26R"}]},"effects":[{"type":"text_color","color":{"r":55,"g":0,"b":0,"a":255}}]},
			{"when":{"field":"flight.gs","op":"equals","value":12},"effects":[{"type":"text_color","color":{"r":99,"g":0,"b":0,"a":255}},
				{"type":"field_blink","field":"gs","value":true},{"type":"target_color","color":{"r":10,"g":0,"b":0,"a":255}}]}
		]})");
	auto evaluate = [&] { return VsmrControlCenterPreview::Evaluate(input, output, error); };
	if (input.HasParseError() || !evaluate() || !error.empty() || output["matches"].Size() != 2 ||
		output.HasMember("icon") || output["normal"]["color"]["r"].GetInt() != 55 ||
		output["detailed"]["color"]["r"].GetInt() != 99) return false;
	const auto& normal = output["normal"]["lines"][0];
	const auto& detailed = output["detailed"]["lines"][0];
	if (normal.Size() != 3 || !normal[0]["bold"].GetBool() || normal[0]["text"] != "AFR123" ||
		normal[2]["text"] != "RLD" || detailed[0]["text"] != "HP" || !detailed[1]["blink"].GetBool()) return false;
	if (output["detailed"]["lines"].Size() != 2) return false;
	const auto& smartGround = output["detailed"]["lines"][1];
	if (smartGround.Size() != 3 || smartGround[0]["text"] != "MIDDLE 2" ||
		smartGround[1]["text"] != "T9" || smartGround[2]["text"] != "~1:30") return false;
	input["sample"]["tobt"].SetNull();
	if (!evaluate() || output["matches"].Size() != 1 || output["icon"]["r"].GetInt() != 10 ||
		output["normal"]["color"]["r"].GetInt() != 99) return false;
	input["rules"][1].AddMember("enabled", false, input.GetAllocator());
	if (!evaluate() || !output["matches"].Empty() || output["normal"].HasMember("color")) return false;
	input["rules"][0]["when"].SetNull();
	return !evaluate() && !error.empty();
}
