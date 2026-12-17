#include "WallpaperEngine/Render/Objects/CImage.h"
#include "WallpaperEngine/Render/Objects/CParticle.h"
#include "WallpaperEngine/Render/Objects/CSound.h"
#include "WallpaperEngine/Render/Objects/CText.h"

#include "WallpaperEngine/Render/WallpaperState.h"

#include "CScene.h"
#include "WallpaperEngine/Logging/Log.h"

#include "WallpaperEngine/Data/Model/Wallpaper.h"
#include "WallpaperEngine/Data/Parsers/ObjectParser.h"
#include "WallpaperEngine/Data/Utils/ScopeGuard.h"
#include "WallpaperEngine/Scripting/ScriptableObject.h"

#include <algorithm>
#include <ranges>

extern float g_Time;
extern float g_TimeLast;

using namespace WallpaperEngine;
using namespace WallpaperEngine::Render;
using namespace WallpaperEngine::Data::Model;
using namespace WallpaperEngine::Data::Parsers;
using namespace WallpaperEngine::Render::Wallpapers;

CScene::CScene (
    const Wallpaper& wallpaper, RenderContext& context, AudioContext& audioContext,
    const WallpaperState::TextureUVsScaling& scalingMode, const uint32_t& clampMode
) : CWallpaper (wallpaper, context, audioContext, scalingMode, clampMode) {
    // caller should check this, if not a std::bad_cast is good to throw
    auto scene = wallpaper.as<Scene> ();

    // setup scripting engine
    this->m_scriptEngine = std::make_unique<Scripting::ScriptEngine> (*this, context.getMediaSource ());
    // setup the scene camera
    this->m_camera = std::make_unique<Camera> (*this, scene->camera);

    float width = scene->camera.projection.width;
    float height = scene->camera.projection.height;

    // detect size if the orthogonal project is auto
    if (scene->camera.projection.isAuto) {
	glm::vec2 maxExtent = { 0.0f, 0.0f };

	for (const auto& object : scene->objects) {
	    if (!object->is<Image> ()) {
		continue;
	    }

	    const auto* image = object->as<Image> ();
	    if (!image->origin || !image->origin->value) {
		continue;
	    }

	    const glm::vec3 origin = image->origin->value->getVec3 ();
	    const glm::vec2 halfSize = image->size / 2.0f;

	    maxExtent.x = glm::max (maxExtent.x, glm::abs (origin.x) + halfSize.x);
	    maxExtent.y = glm::max (maxExtent.y, glm::abs (origin.y) + halfSize.y);
	}

	if (maxExtent.x > 0.0f && maxExtent.y > 0.0f) {
	    width = maxExtent.x * 2.0f;
	    height = maxExtent.y * 2.0f;
	} else {
	    width = this->getContext ().getOutput ().getFullWidth ();
	    height = this->getContext ().getOutput ().getFullHeight ();
	    sLog.debug ("Auto projection: falling back to screen resolution ", width, "x", height);
	}
    }

    this->m_parallaxDisplacement = { 0, 0 };

    if (scene->camera.projection.isPerspective) {
	width = static_cast<float> (this->getContext ().getOutput ().getFullWidth ());
	height = static_cast<float> (this->getContext ().getOutput ().getFullHeight ());
	if (width <= 0.0f || height <= 0.0f) {
	    width = 1920.0f;
	    height = 1080.0f;
	}
	this->m_camera->setPerspectiveProjection (width, height);
    } else {
	this->m_camera->setOrthogonalProjection (width, height);
    }

    // setup framebuffers here as they're required for the scene setup (with depth buffer for 3D & _rt_FullDepthBuffer)
    this->setupFramebuffers (true);

    const uint32_t sceneWidth = this->m_camera->getWidth ();
    const uint32_t sceneHeight = this->m_camera->getHeight ();

    this->_rt_shadowAtlas = this->create (
	"_rt_shadowAtlas", TextureFormat_ARGB8888, TextureFlags_ClampUVs, 1.0, { sceneWidth, sceneHeight },
	{ sceneWidth, sceneHeight }
    );
    this->alias ("_alias_lightCookie", "_rt_shadowAtlas");

    // set clear color
    const glm::vec3 clearColor = scene->colors.clear->value->getVec3 ();

    glClearColor (clearColor.r, clearColor.g, clearColor.b, 1.0f);

    // create all objects based off their dependencies
    for (const auto& object : scene->objects) {
	std::set<int> visiting;
	this->createObject (*object, visiting);
    }

    // copy over objects by render order
    for (const auto& object : scene->objects) {
	std::set<int> visiting;
	this->addObjectToRenderOrder (*object, visiting);
    }

    // In 3D perspective scenes, sort objects back-to-front along the camera view axis
    // (preserving JSON order for coplanar objects via stable_sort) before adding bloom.
    if (scene->camera.projection.isPerspective) {
	const glm::vec3 camEye = this->m_camera->getEye ();
	const glm::vec3 camDir = this->m_camera->getCenter () - camEye;
	const glm::vec3 camFwd = (glm::length (camDir) > 1e-6f) ? glm::normalize (camDir) : glm::vec3 (0.0f, 0.0f, -1.0f);
	auto worldDepth = [this, &camEye, &camFwd] (const CObject* obj) -> float {
	    const Object* cur = &obj->getObject ();
	    glm::vec3 pos (0.0f);
	    int guard = 0;
	    while (cur != nullptr && guard++ < 32) {
		if (cur->origin && cur->origin->value) {
		    pos += cur->origin->value->getVec3 ();
		}
		if (!cur->parent.has_value ()) {
		    break;
		}
		const auto* pObj = this->getObject (cur->parent.value ());
		cur = pObj ? &pObj->getObject () : nullptr;
	    }
	    return glm::dot (pos - camEye, camFwd);
	};
	std::stable_sort (
	    this->m_objectsByRenderOrder.begin (), this->m_objectsByRenderOrder.end (),
	    [&worldDepth] (const CObject* a, const CObject* b) { return worldDepth (a) > worldDepth (b); }
	);
    }

    // create extra framebuffers for the bloom effect
    this->_rt_4FrameBuffer = this->create (
	"_rt_4FrameBuffer", TextureFormat_ARGB8888, TextureFlags_ClampUVs, 1.0, { sceneWidth / 4, sceneHeight / 4 },
	{ sceneWidth / 4, sceneHeight / 4 }
    );
    this->_rt_8FrameBuffer = this->create (
	"_rt_8FrameBuffer", TextureFormat_ARGB8888, TextureFlags_ClampUVs, 1.0, { sceneWidth / 8, sceneHeight / 8 },
	{ sceneWidth / 8, sceneHeight / 8 }
    );
    this->_rt_Bloom = this->create (
	"_rt_Bloom", TextureFormat_ARGB8888, TextureFlags_ClampUVs, 1.0, { sceneWidth / 8, sceneHeight / 8 },
	{ sceneWidth / 8, sceneHeight / 8 }
    );

    //
    // Had to get a little creative with the effects to achieve the same bloom effect without any custom code
    // this custom image loads some effect files from the virtual container to achieve the same bloom effect
    // this approach requires of two extra draw calls due to the way the effect works in official WPE
    // (it renders directly to the screen, whereas here we never do that from a scene)
    //

    const auto bloomOrigin = glm::vec3 { sceneWidth / 2, sceneHeight / 2, 0.0f };
    const auto bloomSize = glm::vec2 { sceneWidth, sceneHeight };

    const JSON bloom
	= { { "image", "models/wpenginelinux.json" },
	    { "name", "bloomimagewpenginelinux" },
	    { "visible", true },
	    { "scale", "1.0 1.0 1.0" },
	    { "angles", "0.0 0.0 0.0" },
	    { "origin",
	      std::to_string (bloomOrigin.x) + " " + std::to_string (bloomOrigin.y) + " "
		  + std::to_string (bloomOrigin.z) },
	    { "size", std::to_string (bloomSize.x) + " " + std::to_string (bloomSize.y) },
	    { "id", -1 },
	    { "effects",
	      JSON::array (
		  { { { "file", "effects/wpenginelinux/bloomeffect.json" },
		      { "id", 15242000 },
		      { "name", "" },
		      { "passes",
			JSON::array (
			    { { { "constantshadervalues",
				  { { "bloomstrength", this->getScene ().camera.bloom.strength->value->getFloat () },
				    { "bloomthreshold",
				      this->getScene ().camera.bloom.threshold->value->getFloat () } } } },
			      { { "constantshadervalues",
				  { { "bloomstrength", this->getScene ().camera.bloom.strength->value->getFloat () },
				    { "bloomthreshold",
				      this->getScene ().camera.bloom.threshold->value->getFloat () } } } },
			      { { "constantshadervalues",
				  { { "bloomstrength", this->getScene ().camera.bloom.strength->value->getFloat () },
				    { "bloomthreshold",
				      this->getScene ().camera.bloom.threshold->value->getFloat () } } } } }
			) } } }
	      ) } };

    // create image for bloom passes
    if (scene->camera.bloom.enabled->value->getBool ()) {
	this->m_bloomObjectData = ObjectParser::parse (bloom, scene->project);
	std::set<int> bloomVisiting;
	this->m_bloomObject = this->createObject (*this->m_bloomObjectData, bloomVisiting);

	if (this->m_bloomObject != nullptr) {
	    this->m_objectsByRenderOrder.push_back (this->m_bloomObject);
	}
    }
}

CScene::~CScene () {
    // Destroy ScriptEngine FIRST so JS GC finalizers never reference deleted CObjects
    this->m_scriptEngine.reset ();

    // bloom object is in the objects list, so no need to explicitly delete it
    this->m_bloomObject = nullptr;

    for (const auto& val : this->m_objects | std::views::values) {
	delete val;
    }

    this->m_objectsByRenderOrder.clear ();
    this->m_objects.clear ();
}

Render::CObject* CScene::createObject (const Object& object, std::set<int>& visiting) {
    Render::CObject* renderObject = nullptr;

    // ensure the item is not loaded already
    if (const auto current = this->m_objects.find (object.id); current != this->m_objects.end ()) {
	return current->second;
    }

    if (!visiting.insert (object.id).second) {
	sLog.error ("Detected cyclic object dependency or parent chain involving object ", object.id);
	return nullptr;
    }
    Data::Utils::ScopeGuard guard ([&visiting, id = object.id] { visiting.erase (id); });

    // check dependencies too!
    for (const auto& cur : object.dependencies) {
	// self-dependency is a possibility...
	if (cur == object.id) {
	    continue;
	}

	const auto dep
	    = std::ranges::find_if (this->getScene ().objects, [&cur] (const auto& o) { return o->id == cur; });

	if (dep != this->getScene ().objects.end ()) {
	    this->createObject (**dep, visiting);
	}
    }

    // check if the item has any parent and also create it first
    if (object.parent.has_value ()) {
	int parentId = object.parent.value ();

	const auto dep = std::ranges::find_if (this->getScene ().objects, [&parentId] (const auto& o) {
	    return o->id == parentId;
	});

	if (dep == this->getScene ().objects.end ()) {
	    sLog.exception ("Cannot find parent ", parentId, " for object ", object.id);
	}

	this->createObject (**dep, visiting);
    }

    renderObject = this->dispatchObjectType (object);

    if (renderObject != nullptr) {
	this->m_objects.emplace (renderObject->getId (), renderObject);
    }

    return renderObject;
}

Render::CObject* CScene::dispatchObjectType (const Object& object) {
    Render::CObject* renderObject = nullptr;

    if (object.is<Image> ()) {
	renderObject = new Objects::CImage (*this, *object.as<Image> ());
    } else if (object.is<Sound> ()) {
	renderObject = new Objects::CSound (*this, *object.as<Sound> ());
    } else if (object.is<Text> ()) {
	renderObject = new Objects::CText (*this, *object.as<Text> ());
    } else if (object.is<Particle> ()) {
	const auto& particleData = *object.as<Particle> ();

	if (this->getContext ().getApp ().getContext ().settings.general.disableParticles == true) {
	    sLog.debug ("Ignoring particle system (disabled in settings): ", particleData.name);
	    return nullptr;
	}

	if (particleData.material == nullptr || particleData.material->material == nullptr) {
	    sLog.error ("Ignoring particle system without a material: ", particleData.name);
	    return nullptr;
	}

	renderObject = new Objects::CParticle (*this, particleData);
    } else {
	sLog.debug ("Creating scriptable transform group object: ", object.id);
	renderObject = new Scripting::ScriptableObject (*this, object);
    }

    try {
	renderObject->setup ();
    } catch (const std::exception& e) {
	sLog.error ("Failed to setup object ", object.id, ": ", e.what ());
	if (renderObject->is<Scripting::ScriptableObject> () && this->m_scriptEngine != nullptr) {
	    this->m_scriptEngine->unregisterLayer (renderObject->as<Scripting::ScriptableObject> ());
	}
	delete renderObject;
	renderObject = nullptr;
    }

    return renderObject;
}

void CScene::addObjectToRenderOrder (const Object& object, std::set<int>& visiting) {
    const auto obj = this->m_objects.find (object.id);

    // ignores not created objects like particle systems
    if (obj == this->m_objects.end ()) {
	return;
    }

    if (!visiting.insert (object.id).second) {
	sLog.error ("Detected cyclic render dependency involving object ", object.id);
	return;
    }
    Data::Utils::ScopeGuard guard ([&visiting, id = object.id] { visiting.erase (id); });

    // take into account any dependency first
    for (const auto& dep : object.dependencies) {
	// self-dependency is possible
	if (dep == object.id) {
	    continue;
	}

	// add the dependency to the list if it's created
	auto depIt = std::ranges::find_if (this->getScene ().objects, [&dep] (const auto& o) { return o->id == dep; });

	if (depIt != this->getScene ().objects.end ()) {
	    this->addObjectToRenderOrder (**depIt, visiting);
	} else {
	    sLog.error ("Cannot find dependency ", dep, " for object ", object.id);
	}
    }

    // ensure we're added only once to the render list
    const auto renderIt = std::ranges::find_if (this->m_objectsByRenderOrder, [&object] (const auto& o) {
	return o->getId () == object.id;
    });

    if (renderIt == this->m_objectsByRenderOrder.end ()) {
	this->m_objectsByRenderOrder.emplace_back (obj->second);
    }
}

void CScene::setPause (const bool newState) {
    for (const auto* cur : this->m_objectsByRenderOrder) {
	if (!cur->is<Objects::CImage> ()) {
	    continue;
	}
	const auto texture = cur->as<Objects::CImage> ()->getTexture ();
	if (texture != nullptr) {
	    texture->setPause (newState);
	}
    }
}

ScriptEngine& CScene::getScriptEngine () const { return *this->m_scriptEngine; }
Camera& CScene::getCamera () const { return *this->m_camera; }

void CScene::renderFrame (const glm::ivec4& viewport) {
    // ensure the virtual mouse position is up to date
    this->updateMouse (viewport);

    // update the parallax position if required
    if (this->getScene ().camera.parallax.enabled->value->getBool ()
	&& !this->getContext ().getApp ().getContext ().settings.mouse.disableparallax) {
	const float influence = this->getScene ().camera.parallax.mouseInfluence->value->getFloat ();
	const float amount = this->getScene ().camera.parallax.amount->value->getFloat ();
	const float delay = glm::clamp (
	    this->getScene ().camera.parallax.delay->value->getFloat () * (g_Time - g_TimeLast), 0.0f, 1.0f
	);

	const glm::vec2 centeredMouse = this->m_mousePosition - glm::vec2 (0.5f, 0.5f);
	this->m_parallaxDisplacement
	    = glm::mix (this->m_parallaxDisplacement, (centeredMouse * amount) * influence, delay);
    }

    // tick keyframe timeline animations and dispatch cursor hit-testing events
    const float dt = std::clamp (this->getDeltaTime (), 0.0f, 0.1f);
    this->tickTimelineAnimations (dt);
    this->updateCursorEvents ();

    // run a tick in the javascript logic
    this->getScriptEngine ().tick ();

    // update main textures for images
    for (const auto& cur : this->m_objectsByRenderOrder) {
	if (!cur->is<Objects::CImage> ()) {
	    continue;
	}

	const Objects::CImage* image = cur->as<Objects::CImage> ();

#if !NDEBUG
	const std::string message = "Updating texture " + image->getImage ().model->filename;

	glPushDebugGroup (GL_DEBUG_SOURCE_APPLICATION, 0, -1, message.c_str ());
#endif

	image->getTexture ()->update ();

#if !NDEBUG
	glPopDebugGroup ();
#endif
    }

    // bind the vertex array
    glBindVertexArray (this->m_vaoBuffer);
    // use the scene's framebuffer by default
    glBindFramebuffer (GL_FRAMEBUFFER, this->getWallpaperFramebuffer ());
    // ensure we render over the whole framebuffer
    glViewport (0, 0, this->m_sceneFBO->getRealWidth (), this->m_sceneFBO->getRealHeight ());

    glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    for (const auto& cur : this->m_objectsByRenderOrder) {
	const auto& debug = this->getContext ().getApp ().getContext ().settings.render.debug;
	if (debug.objectFilter.has_value () && cur->getId () != debug.objectFilter.value ()) {
	    continue;
	}
	if (std::ranges::find (debug.skipObjects, cur->getId ()) != debug.skipObjects.end ()) {
	    continue;
	}

	cur->render ();
    }
}

void CScene::updateMouse (const glm::ivec4& viewport) {
    if (viewport.z <= 0 || viewport.w <= 0) {
	return;
    }

    // update virtual mouse position first
    const glm::dvec2 position = this->getContext ().getInputContext ().getMouseInput ().position ();

    // rollover the position to the last
    this->m_mousePositionLast = this->m_mousePosition;

    // calculate the current position of the mouse in viewport space [0, 1]
    const double mouseX = glm::clamp ((position.x - viewport.x) / static_cast<double> (viewport.z), 0.0, 1.0);
    // Normalize Y coordinate (OpenGL convention: 0=bottom, 1=top)
    // Both Wayland and GLFW drivers report position.y with 0=bottom, viewport.w=top.
    const double normalizedMouseY
	= glm::clamp ((position.y - viewport.y) / static_cast<double> (viewport.w), 0.0, 1.0);

    // Account for UV cropping when using fill/fit scaling modes.
    // WallpaperState swaps vstart/vend depending on vflip (Wayland/X11 desktop vs X11 root),
    // so normalize to [vMin, vMax] to guarantee identical cursor Y polarity across all backends.
    const auto uvs = this->getState ().getTextureUVs ();
    const double uMin = std::min (uvs.ustart, uvs.uend);
    const double uMax = std::max (uvs.ustart, uvs.uend);
    const double vMin = std::min (uvs.vstart, uvs.vend);
    const double vMax = std::max (uvs.vstart, uvs.vend);

    // Map mouse position from viewport space to scene UV space (0=bottom, 1=top for particles & hitTest)
    this->m_mousePositionNormalized.x = static_cast<float> (uMin + mouseX * (uMax - uMin));
    this->m_mousePositionNormalized.y = static_cast<float> (vMin + normalizedMouseY * (vMax - vMin));

    // Invert Y to match what shaders (g_PointerPosition) and parallax expect (0=top, 1=bottom)
    const double mouseY = 1.0 - normalizedMouseY;

    this->m_mousePosition.x = this->m_mousePositionNormalized.x;
    this->m_mousePosition.y = static_cast<float> (vMin + mouseY * (vMax - vMin));
}

void CScene::tickTimelineAnimations (float dt) {
    if (dt <= 0.0f) {
	return;
    }

    for (auto* cur : this->m_objectsByRenderOrder) {
	if (cur->is<Scripting::ScriptableObject> ()) {
	    auto* scriptable = cur->as<Scripting::ScriptableObject> ();
	    for (const auto& [name, entry] : scriptable->getProperties ()) {
		entry.value.tickTimeline (dt);
	    }
	}
	if (cur->is<Objects::CImage> ()) {
	    const auto& img = cur->as<Objects::CImage> ()->getImage ();
	    for (const auto& eff : img.effects) {
		if (eff->visible && eff->visible->value) {
		    eff->visible->value->tickTimeline (dt);
		}
		for (const auto& passOvr : eff->passOverrides) {
		    for (const auto& [constName, setting] : passOvr->constants) {
			if (setting && setting->value) {
			    setting->value->tickTimeline (dt);
			}
		    }
		}
	    }
	}
    }
}

void CScene::updateCursorEvents () {
    const float sceneW = static_cast<float> (this->getWidth ());
    const float sceneH = static_cast<float> (this->getHeight ());
    const glm::vec2 scenePos {
	this->m_mousePositionNormalized.x * sceneW,
	this->m_mousePositionNormalized.y * sceneH,
    };

    const bool leftDown = this->getContext ().getInputContext ().getMouseInput ().leftClick ()
	== Input::MouseClickStatus::Clicked;
    const bool moved = (scenePos.x != this->m_lastCursorScenePos.x || scenePos.y != this->m_lastCursorScenePos.y);
    const bool leftPressedNow = !this->m_lastLeftClick && leftDown;
    const bool leftReleasedNow = this->m_lastLeftClick && !leftDown;

    std::set<int> currentHovered;
    for (auto* cur : this->m_objectsByRenderOrder) {
	if (!cur->is<Objects::CImage> ()) {
	    continue;
	}
	const auto* img = cur->as<Objects::CImage> ();
	if (!img->hitTest (scenePos)) {
	    continue;
	}

	const int id = img->getId ();
	currentHovered.insert (id);

	if (!this->m_hoveredObjects.contains (id)) {
	    this->m_scriptEngine->dispatchCursorEvent (id, "cursorEnter", scenePos);
	} else if (moved) {
	    this->m_scriptEngine->dispatchCursorEvent (id, "cursorMove", scenePos);
	}

	if (leftPressedNow) {
	    this->m_pressedObjects.insert (id);
	    this->m_scriptEngine->dispatchCursorEvent (id, "cursorDown", scenePos);
	}
    }

    for (const int prevId : this->m_hoveredObjects) {
	if (!currentHovered.contains (prevId)) {
	    this->m_scriptEngine->dispatchCursorEvent (prevId, "cursorLeave", scenePos);
	}
    }

    if (leftReleasedNow) {
	for (const int pressedId : this->m_pressedObjects) {
	    this->m_scriptEngine->dispatchCursorEvent (pressedId, "cursorUp", scenePos);
	    if (currentHovered.contains (pressedId)) {
		this->m_scriptEngine->dispatchCursorEvent (pressedId, "cursorClick", scenePos);
	    }
	}
	this->m_pressedObjects.clear ();
    }

    this->m_hoveredObjects = std::move (currentHovered);
    this->m_lastLeftClick = leftDown;
    this->m_lastCursorScenePos = scenePos;
}

const Scene& CScene::getScene () const { return *this->getWallpaperData ().as<Scene> (); }

int CScene::getWidth () const { return this->m_camera->getWidth (); }

int CScene::getHeight () const { return this->m_camera->getHeight (); }

float CScene::getTime () const { return g_Time; }

float CScene::getDeltaTime () const { return g_Time - g_TimeLast; }

float CScene::getFps () const {
    const float dt = g_Time - g_TimeLast;
    // Guard against the first frame (where g_TimeLast is 0 so dt == g_Time)
    // and division by zero on the very first call.
    if (dt <= 1e-6f) {
	return 60.0f;
    }
    return 1.0f / dt;
}

const glm::vec2* CScene::getMousePosition () const { return &this->m_mousePosition; }

const glm::vec2* CScene::getMousePositionLast () const { return &this->m_mousePositionLast; }

const glm::vec2* CScene::getMousePositionNormalized () const { return &this->m_mousePositionNormalized; }

const glm::vec2* CScene::getParallaxDisplacement () const { return &this->m_parallaxDisplacement; }

const std::vector<CObject*>& CScene::getObjectsByRenderOrder () const { return this->m_objectsByRenderOrder; }

const CObject* CScene::getObject (int id) const {
    const auto object = this->m_objects.find (id);
    return object == this->m_objects.end () ? nullptr : object->second;
}
