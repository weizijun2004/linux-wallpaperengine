#include "DynamicValue.h"
#include "UserSetting.h"

#include "WallpaperEngine/Data/Utils/ScopeGuard.h"
#include "WallpaperEngine/Logging/Log.h"
#include "WallpaperEngine/Scripting/ScriptEngine.h"

#include <algorithm>
#include <cmath>

using namespace WallpaperEngine::Data::Model;

DynamicValue::DynamicValue (const DynamicValue& other) {
    this->DynamicValue::update (other, UpdateSource::Initialization);
}

DynamicValue::DynamicValue (const glm::vec4& value) {
    this->DynamicValue::update (value, UpdateSource::Initialization);
}

DynamicValue::DynamicValue (const glm::vec3& value) {
    this->DynamicValue::update (value, UpdateSource::Initialization);
}

DynamicValue::DynamicValue (const glm::vec2& value) {
    this->DynamicValue::update (value, UpdateSource::Initialization);
}

DynamicValue::DynamicValue (float value) { this->DynamicValue::update (value, UpdateSource::Initialization); }

DynamicValue::DynamicValue (int value) { this->DynamicValue::update (value, UpdateSource::Initialization); }

DynamicValue::DynamicValue (bool value) { this->DynamicValue::update (value, UpdateSource::Initialization); }

DynamicValue::DynamicValue (const std::string& value) {
    this->DynamicValue::update (value, UpdateSource::Initialization);
}

DynamicValue::DynamicValue (const Model::Color& value) {
    this->DynamicValue::update (value, UpdateSource::Initialization);
}

DynamicValue::~DynamicValue () {
    // TODO: PROPERLY FIX THESE
    if (this->m_aliveFlag) {
	*this->m_aliveFlag = false;
    }
    this->disconnect ();
    this->m_listeners.clear ();
}

const glm::vec4& DynamicValue::getVec4 () const { return this->m_vec4; }

const glm::vec3& DynamicValue::getVec3 () const { return this->m_vec3; }

const glm::vec2& DynamicValue::getVec2 () const { return this->m_vec2; }

const float& DynamicValue::getFloat () const { return this->m_float; }

const int& DynamicValue::getInt () const { return this->m_int; }

const bool& DynamicValue::getBool () const { return this->m_bool; }

const std::string& DynamicValue::getString () const { return this->m_string; }

DynamicValue::UnderlyingType DynamicValue::getType () const { return this->m_type; }

std::string DynamicValue::toString () const {
    switch (this->m_type) {
	case UnderlyingType::Float:
	    return std::to_string (this->m_float);
	case UnderlyingType::Int:
	    return std::to_string (this->m_int);
	case UnderlyingType::Boolean:
	    return std::to_string (this->m_bool);
	case UnderlyingType::Vec2:
	    return std::to_string (this->m_vec2.x) + ", " + std::to_string (this->m_vec2.y);
	case UnderlyingType::Vec3:
	    return std::to_string (this->m_vec3.x) + ", " + std::to_string (this->m_vec3.y) + ", "
		+ std::to_string (this->m_vec3.z);
	case UnderlyingType::Vec4:
	    return std::to_string (this->m_vec4.x) + ", " + std::to_string (this->m_vec4.y) + ", "
		+ std::to_string (this->m_vec4.z) + ", " + std::to_string (this->m_vec4.w);
	case UnderlyingType::String:
	    return this->m_string;
	default:
	    return "Unknown conversion for dynamic value of type: " + std::to_string (static_cast<int> (this->m_type));
    }
}

void DynamicValue::update (const float newValue, UpdateSource source) {
    this->m_vec4 = glm::vec4 (newValue);
    this->m_vec3 = glm::vec3 (newValue);
    this->m_vec2 = glm::vec2 (newValue);
    this->m_float = newValue;
    this->m_int = static_cast<int> (newValue);
    this->m_bool = static_cast<int> (newValue) != 0;
    this->m_string = "";
    this->m_type = UnderlyingType::Float;

    this->propagate (source);
}

void DynamicValue::update (const int newValue, UpdateSource source) {
    this->m_vec4 = glm::vec4 (static_cast<float> (newValue));
    this->m_vec3 = glm::vec3 (static_cast<float> (newValue));
    this->m_vec2 = glm::vec2 (static_cast<float> (newValue));
    this->m_float = static_cast<float> (newValue);
    this->m_int = newValue;
    this->m_bool = newValue != 0;
    this->m_string = "";
    this->m_type = UnderlyingType::Int;

    this->propagate (source);
}

void DynamicValue::update (const bool newValue, UpdateSource source) {
    this->m_vec4 = glm::vec4 (newValue);
    this->m_vec3 = glm::vec3 (newValue);
    this->m_vec2 = glm::vec2 (newValue);
    this->m_float = newValue;
    this->m_int = newValue;
    this->m_bool = newValue;
    this->m_string = "";
    this->m_type = UnderlyingType::Boolean;

    this->propagate (source);
}

void DynamicValue::update (const glm::vec2& newValue, UpdateSource source) {
    this->m_vec2 = newValue;
    this->m_vec3 = glm::vec3 (newValue, 0.0f);
    this->m_vec4 = glm::vec4 (newValue, 0.0f, 0.0f);
    this->m_float = newValue.x;
    this->m_int = static_cast<int> (newValue.x);
    this->m_bool = newValue.x != 0.0f;
    this->m_string = "";
    this->m_type = UnderlyingType::Vec2;

    this->propagate (source);
}

void DynamicValue::update (const glm::vec3& newValue, UpdateSource source) {
    this->m_vec2 = glm::vec2 (newValue);
    this->m_vec3 = newValue;
    this->m_vec4 = glm::vec4 (newValue, 0.0f);
    this->m_float = newValue.x;
    this->m_int = static_cast<int> (newValue.x);
    this->m_bool = newValue.x != 0.0f;
    this->m_string = "";
    this->m_type = UnderlyingType::Vec3;

    this->propagate (source);
}

void DynamicValue::update (const glm::vec4& newValue, UpdateSource source) {
    this->m_vec2 = glm::vec2 (newValue);
    this->m_vec3 = glm::vec3 (newValue);
    this->m_vec4 = newValue;
    this->m_float = newValue.x;
    this->m_int = static_cast<int> (newValue.x);
    this->m_bool = newValue.x != 0.0f;
    this->m_string = "";
    this->m_type = UnderlyingType::Vec4;

    this->propagate (source);
}

void DynamicValue::update (const std::string& newValue, UpdateSource source) {
    this->m_vec2 = glm::vec2 (0.0f);
    this->m_vec3 = glm::vec3 (0.0f);
    this->m_vec4 = glm::vec4 (0.0f);
    this->m_float = 0.0f;
    this->m_int = 0;
    this->m_bool = false;
    this->m_string = newValue;
    this->m_type = UnderlyingType::String;

    if (this->m_condition.has_value ()) {
	const bool boolValue = this->m_condition.value ().condition == newValue;
	this->m_vec2 = glm::vec2 (boolValue ? 1.0f : 0.0f);
	this->m_vec3 = glm::vec3 (boolValue ? 1.0f : 0.0f);
	this->m_vec4 = glm::vec4 (boolValue ? 1.0f : 0.0f);
	this->m_float = boolValue ? 1.0f : 0.0f;
	this->m_int = boolValue ? 1 : 0;
	this->m_bool = boolValue;
	this->m_type = UnderlyingType::Boolean;
    }

    this->propagate (source);
}

void DynamicValue::update (const Model::Color& newValue, UpdateSource source) {
    this->m_vec2 = glm::vec2 (newValue.r, newValue.g);
    this->m_vec3 = glm::vec3 (newValue.r, newValue.g, newValue.b);
    this->m_vec4 = glm::vec4 (newValue.r, newValue.g, newValue.b, newValue.a);
    this->m_float = newValue.r;
    this->m_int = 255 * newValue.r;
    this->m_bool = newValue.a != 0.0f;
    this->m_string = "";
    this->m_type = UnderlyingType::Vec4;

    this->propagate (source);
}

void DynamicValue::update (const DynamicValue& other, UpdateSource source) {
    this->m_vec2 = other.getVec2 ();
    this->m_vec3 = other.getVec3 ();
    this->m_vec4 = other.getVec4 ();
    this->m_float = other.getFloat ();
    this->m_int = other.getInt ();
    this->m_bool = other.getBool ();
    this->m_string = other.getString ();
    this->m_type = other.getType ();

    if (this->m_condition.has_value () && other.getType () == UnderlyingType::String) {
	const bool boolValue = this->m_condition.value ().condition == other.getString ();
	this->m_vec2 = glm::vec2 (boolValue ? 1.0f : 0.0f);
	this->m_vec3 = glm::vec3 (boolValue ? 1.0f : 0.0f);
	this->m_vec4 = glm::vec4 (boolValue ? 1.0f : 0.0f);
	this->m_float = boolValue ? 1.0f : 0.0f;
	this->m_int = boolValue ? 1 : 0;
	this->m_bool = boolValue;
	this->m_type = UnderlyingType::Boolean;
    }

    this->propagate (source);
}

void DynamicValue::update (UpdateSource source) {
    this->m_vec2 = glm::vec2 (0.0f);
    this->m_vec3 = glm::vec3 (0.0f);
    this->m_vec4 = glm::vec4 (0.0f);
    this->m_float = 0.0f;
    this->m_int = 0;
    this->m_bool = false;
    this->m_type = UnderlyingType::Null;

    this->propagate (source);
}

std::function<void ()> DynamicValue::listen (const std::function<void (const DynamicValue&, UpdateSource)>& callback) {
    const auto it = this->m_listeners.insert (this->m_listeners.end (), callback);
    auto alive = this->m_aliveFlag;

    return [this, it, alive] {
	if (!alive || !*alive) {
	    return;
	}
	this->m_listeners.erase (it);
    };
}

void DynamicValue::connect (DynamicValue* other) {
    const auto lambda = [this] (const DynamicValue& other, UpdateSource source) {
	// null is a special case, copying everything to 0 is different,
	// so calling the update without parameters is required
	if (other.getType () == UnderlyingType::Null) {
	    this->update (source);
	} else {
	    this->update (other, source);
	}
    };

    const auto deregisterFunction = other->listen (lambda);

    // same update cycle has to happen as in the lambda, so trigger it
    lambda (*other, UpdateSource::Initialization);

    this->m_connections.push_back (deregisterFunction);
}

void DynamicValue::disconnect () {
    for (const auto& deregister : this->m_connections) {
	if (!deregister) {
	    continue;
	}
	try {
	    deregister ();
	} catch (...) {
	    sLog.error ("Exception during listener deregistration");
	}
    }

    this->m_connections.clear ();
}

void DynamicValue::attachCondition (const ConditionInfo& condition) { this->m_condition = condition; }

void DynamicValue::setScriptSource (const std::string& source) { this->m_scriptSource = source; }

void DynamicValue::clearScriptSource () { this->m_scriptSource = std::nullopt; }

const std::optional<std::string>& DynamicValue::getScriptSource () const { return this->m_scriptSource; }

std::map<std::string, UserSettingUniquePtr>& DynamicValue::getProperties () { return this->m_properties; }

void DynamicValue::setProperties (std::map<std::string, UserSettingUniquePtr> properties) {
    this->m_properties = std::move (properties);
}

void DynamicValue::setTimelineAnimation (TimelineAnimation animation) {
    this->m_timelineAnimation = std::move (animation);
    // Evaluate initial frame (frame 0) immediately so startpaused timelines match WE's frame-0 value
    if (!this->m_timelineAnimation->channels.empty ()) {
	this->m_timelineAnimation->applyCurrentFrame (*this, static_cast<int> (UpdateSource::Initialization));
	this->m_timelineAnimation->dirty = false;
    }
}

TimelineAnimation* DynamicValue::getTimelineAnimation () {
    return this->m_timelineAnimation.has_value () ? &this->m_timelineAnimation.value () : nullptr;
}

const TimelineAnimation* DynamicValue::getTimelineAnimation () const {
    return this->m_timelineAnimation.has_value () ? &this->m_timelineAnimation.value () : nullptr;
}

void DynamicValue::tickTimeline (float dt) {
    if (this->m_timelineAnimation.has_value ()) {
	this->m_timelineAnimation->tick (dt, *this);
    }
}

void TimelineAnimation::play () {
    this->playing = true;
    this->dirty = true;
    if (this->mode == "single" && this->length > 0.0f && this->currentFrame >= this->length) {
	this->currentFrame = 0.0f;
    }
}

void TimelineAnimation::pause () { this->playing = false; }

void TimelineAnimation::stop () {
    this->playing = false;
    this->currentFrame = 0.0f;
    this->dirty = true;
}

void TimelineAnimation::setFrame (float frame) {
    if (this->length > 0.0f) {
	this->currentFrame = std::clamp (frame, 0.0f, this->length);
    } else {
	this->currentFrame = std::max (0.0f, frame);
    }
    this->dirty = true;
}

float TimelineAnimation::sampleChannel (size_t channelIndex, float frame) const {
    if (channelIndex >= this->channels.size () || this->channels[channelIndex].empty ()) {
	return 0.0f;
    }
    const auto& keys = this->channels[channelIndex];
    if (keys.size () == 1 || frame <= keys.front ().frame) {
	return keys.front ().value;
    }
    if (frame >= keys.back ().frame) {
	return keys.back ().value;
    }
    for (size_t i = 0; i + 1 < keys.size (); i++) {
	if (frame >= keys[i].frame && frame <= keys[i + 1].frame) {
	    const float span = keys[i + 1].frame - keys[i].frame;
	    const float t = (span > 1e-6f) ? ((frame - keys[i].frame) / span) : 0.0f;
	    // Smoothstep Hermite curve matching default locked tangents
	    const float smoothT = t * t * (3.0f - 2.0f * t);
	    return keys[i].value + (keys[i + 1].value - keys[i].value) * smoothT;
	}
    }
    return keys.back ().value;
}

void TimelineAnimation::applyCurrentFrame (DynamicValue& owner, int updateSource) {
    if (this->channels.empty ()) {
	return;
    }

    float evalFrame = this->currentFrame;
    if (this->mode == "mirror" && this->length > 0.0f && evalFrame > this->length) {
	evalFrame = this->length * 2.0f - evalFrame;
    }

    const auto source = static_cast<DynamicValue::UpdateSource> (updateSource);
    const size_t n = this->channels.size ();
    if (n == 1) {
	owner.update (this->sampleChannel (0, evalFrame), source);
    } else if (n == 2) {
	owner.update (glm::vec2 (this->sampleChannel (0, evalFrame), this->sampleChannel (1, evalFrame)), source);
    } else if (n == 3) {
	owner.update (
	    glm::vec3 (
		this->sampleChannel (0, evalFrame), this->sampleChannel (1, evalFrame),
		this->sampleChannel (2, evalFrame)
	    ),
	    source
	);
    } else {
	owner.update (
	    glm::vec4 (
		this->sampleChannel (0, evalFrame), this->sampleChannel (1, evalFrame),
		this->sampleChannel (2, evalFrame), this->sampleChannel (3, evalFrame)
	    ),
	    source
	);
    }
}

void TimelineAnimation::tick (float dt, DynamicValue& owner) {
    if (this->channels.empty () || (!this->playing && !this->dirty)) {
	return;
    }
    if (this->playing && this->length > 0.0f && dt > 0.0f) {
	this->currentFrame += dt * this->fps * this->rate;
	if (this->mode == "single") {
	    if (this->currentFrame >= this->length) {
		this->currentFrame = this->length;
		this->playing = false;
	    } else if (this->currentFrame < 0.0f) {
		this->currentFrame = 0.0f;
		this->playing = false;
	    }
	} else if (this->mode == "mirror") {
	    const float period = this->length * 2.0f;
	    this->currentFrame = std::fmod (this->currentFrame, period);
	    if (this->currentFrame < 0.0f) {
		this->currentFrame += period;
	    }
	} else {
	    this->currentFrame = std::fmod (this->currentFrame, this->length);
	    if (this->currentFrame < 0.0f) {
		this->currentFrame += this->length;
	    }
	}
    }

    this->dirty = false;
    this->applyCurrentFrame (owner, static_cast<int> (DynamicValue::UpdateSource::Script));
}

void DynamicValue::propagate (UpdateSource source) const {
    for (const auto& callback : this->m_listeners) {
	callback (*this, source);
    }
}
