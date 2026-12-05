#include "DynamicValueParser.h"

#include "UserSettingParser.h"
#include "WallpaperEngine/Data/Model/DynamicValue.h"
#include <algorithm>

using namespace WallpaperEngine::Data::Parsers;

DynamicValueUniquePtr DynamicValueParser::parse (const json& data, const Properties& properties, bool expectColor) {
    auto value = std::make_unique<DynamicValue> ();
    auto valueIt = data;
    std::optional<std::string> scriptSource = std::nullopt;
    std::optional<json> scriptPropsJson = std::nullopt;
    std::optional<json> animJson = std::nullopt;

    if (data.is_object ()) {
	const auto user = data.optional ("user");
	const auto script = data.optional ("script");
	const auto val = data.optional ("value");
	const auto anim = data.optional ("animation");

	if (anim.has_value () && anim->is_object ()) {
	    animJson = *anim;
	}

	if (val.has_value ()) {
	    valueIt = *val;
	} else if (
	    (script.has_value () && !script->is_null ()) || (user.has_value () && !user->is_null ())
	    || animJson.has_value ()
	) {
	    valueIt = json ();
	} else {
	    valueIt = data.require ("value", "User setting must have a value");
	}

	if (script.has_value () && !script->is_null ()) {
	    scriptSource = script->get<std::string> ();
	    scriptPropsJson = data.optional ("scriptproperties");
	}
    }

    // actual value parsing
    if (valueIt.is_string ()) {
	if (expectColor) {
	    value->update (Builders::ColorBuilder::parse (valueIt), DynamicValue::UpdateSource::Initialization);
	} else {
	    std::string str = valueIt;
	    int size = Builders::VectorBuilder::preparseSize (str);

	    if (size == 1) {
		// scalar? text value?
		std::size_t parsed = 0;
		try {
		    float f = std::stof (str, &parsed);

		    if (parsed == str.size ()) {
			value->update (f, DynamicValue::UpdateSource::Initialization);
		    } else {
			value->update (str, DynamicValue::UpdateSource::Initialization);
		    }
		} catch (const std::exception&) {
		    value->update (str, DynamicValue::UpdateSource::Initialization);
		}
	    } else if (size == 2) {
		value->update (static_cast<glm::vec2> (valueIt), DynamicValue::UpdateSource::Initialization);
	    } else if (size == 3) {
		value->update (static_cast<glm::vec3> (valueIt), DynamicValue::UpdateSource::Initialization);
	    } else {
		value->update (static_cast<glm::vec4> (valueIt), DynamicValue::UpdateSource::Initialization);
	    }
	}
    } else if (valueIt.is_number_integer ()) {
	value->update (valueIt.get<int> (), DynamicValue::UpdateSource::Initialization);
    } else if (valueIt.is_number_float ()) {
	value->update (valueIt.get<float> (), DynamicValue::UpdateSource::Initialization);
    } else if (valueIt.is_boolean ()) {
	value->update (valueIt.get<bool> (), DynamicValue::UpdateSource::Initialization);
    } else if (valueIt.is_null ()) {
	// null value with no connection to property
	value->update (DynamicValue::UpdateSource::Initialization);
    }

    if (scriptSource.has_value ()) {
	std::map<std::string, UserSettingUniquePtr> scriptProps;

	if (scriptPropsJson.has_value () && scriptPropsJson->is_object ()) {
	    for (const auto& [key, propData] : scriptPropsJson->items ()) {
		scriptProps[key] = UserSettingParser::parse (propData, properties);
	    }
	}

	value->setProperties (std::move (scriptProps));
	value->setScriptSource (scriptSource.value ());
    }

    if (animJson.has_value ()) {
	TimelineAnimation anim;
	const auto& a = animJson.value ();
	const auto optsIt = a.find ("options");
	if (optsIt != a.end () && optsIt->is_object ()) {
	    const auto& opts = *optsIt;
	    if (opts.contains ("name") && opts["name"].is_string ()) {
		anim.name = opts["name"].get<std::string> ();
	    }
	    if (opts.contains ("mode") && opts["mode"].is_string ()) {
		anim.mode = opts["mode"].get<std::string> ();
	    }
	    if (opts.contains ("fps") && opts["fps"].is_number ()) {
		anim.fps = std::max (0.001f, opts["fps"].get<float> ());
	    }
	    if (opts.contains ("length") && opts["length"].is_number ()) {
		anim.length = std::max (0.0f, opts["length"].get<float> ());
	    }
	    if (opts.contains ("startpaused") && opts["startpaused"].is_boolean ()) {
		anim.playing = !opts["startpaused"].get<bool> ();
	    }
	}

	const char* chanNames[4] = { "c0", "c1", "c2", "c3" };
	for (int ci = 0; ci < 4; ci++) {
	    const auto chIt = a.find (chanNames[ci]);
	    if (chIt == a.end () || !chIt->is_array ()) {
		break;
	    }
	    std::vector<TimelineKeyframe> keys;
	    for (const auto& k : *chIt) {
		if (!k.is_object ()) {
		    continue;
		}
		TimelineKeyframe kf;
		if (k.contains ("frame") && k["frame"].is_number ()) {
		    kf.frame = k["frame"].get<float> ();
		}
		if (k.contains ("value") && k["value"].is_number ()) {
		    kf.value = k["value"].get<float> ();
		}
		keys.push_back (kf);
	    }
	    std::sort (keys.begin (), keys.end (), [] (const TimelineKeyframe& lhs, const TimelineKeyframe& rhs) {
		return lhs.frame < rhs.frame;
	    });
	    if (!keys.empty () && anim.length <= 0.0f) {
		anim.length = keys.back ().frame;
	    }
	    anim.channels.push_back (std::move (keys));
	}

	if (!anim.channels.empty ()) {
	    value->setTimelineAnimation (std::move (anim));
	}
    }

    return value;
}