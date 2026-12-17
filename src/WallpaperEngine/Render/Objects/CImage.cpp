#include "CImage.h"

#include "CRenderable.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <iterator>
#include <optional>
#include <sstream>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtx/rotate_vector.hpp>
#undef GLM_ENABLE_EXPERIMENTAL

#include "WallpaperEngine/Data/Model/DynamicValue.h"
#include "WallpaperEngine/Data/Model/Material.h"
#include "WallpaperEngine/Data/Model/Object.h"
#include "WallpaperEngine/Data/Model/UserSetting.h"
#include "WallpaperEngine/Data/Parsers/MaterialParser.h"
#include "WallpaperEngine/Data/Utils/BinaryReader.h"
#include "WallpaperEngine/Data/Utils/MemoryStream.h"
#include "WallpaperEngine/Logging/Log.h"

using namespace WallpaperEngine;
using namespace WallpaperEngine::Render::Objects;
using namespace WallpaperEngine::Render::Objects::Effects;
using namespace WallpaperEngine::Data::Parsers;
using namespace WallpaperEngine::Data::Builders;
using namespace WallpaperEngine::Data::Utils;

namespace {
glm::vec2 rotateVec2 (const glm::vec2& value, float angle) {
    const float cosAngle = std::cos (angle);
    const float sinAngle = std::sin (angle);
    return { value.x * cosAngle - value.y * sinAngle, value.x * sinAngle + value.y * cosAngle };
}

bool isMagentaNeonTint (const glm::vec3& color) { return color.r > 0.55f && color.g < 0.25f && color.b > 0.45f; }

std::optional<glm::vec3> findMagentaCompositeTint (const Image& image, const std::vector<int>& skippedEffectIds) {
    for (const auto& effect : image.effects) {
	if (std::find (skippedEffectIds.begin (), skippedEffectIds.end (), static_cast<int> (effect->id))
	    != skippedEffectIds.end ()) {
	    continue;
	}
	if (!effect->visible->value->getBool ()) {
	    continue;
	}

	for (const auto& passOverride : effect->passOverrides) {
	    const auto compositeCombo = passOverride->combos.find ("COMPOSITE");
	    if (compositeCombo == passOverride->combos.end () || compositeCombo->second != 2) {
		continue;
	    }

	    const auto compositeColor = passOverride->constants.find ("compositecolor");
	    if (compositeColor == passOverride->constants.end () || compositeColor->second == nullptr
		|| compositeColor->second->value == nullptr) {
		continue;
	    }

	    const auto tint = compositeColor->second->value->getVec3 ();
	    if (isMagentaNeonTint (tint)) {
		return tint;
	    }
	}
    }

    return std::nullopt;
}

struct PuppetMeshBlock {
    size_t headerOffset = 0;
    size_t verticesOffset = 0;
    uint32_t vertexBytes = 0;
    uint32_t indexBytes = 0;
    size_t vertexStride = 80;
};

std::string readCString (const std::vector<char>& data, size_t& pos) {
    if (pos >= data.size ()) {
	return {};
    }
    size_t end = pos;
    while (end < data.size () && data[end] != '\0') {
	++end;
    }
    std::string result (data.data () + pos, end - pos);
    pos = (end < data.size ()) ? (end + 1) : data.size ();
    return result;
}

template <typename T> bool readPOD (const std::vector<char>& data, size_t& pos, T& out) {
    if (pos + sizeof (T) > data.size ()) {
	return false;
    }
    std::memcpy (&out, data.data () + pos, sizeof (T));
    pos += sizeof (T);
    return true;
}

std::optional<PuppetMeshBlock> findPuppetMeshBlock (const std::vector<char>& data, size_t startOffset, size_t mdlsOffset) {
    // Match [vertexBytes][vertices][indexBytes][indices] ending at or before mdlsOffset.
    // MDLV0016/0019 end right at mdlsOffset; MDLV0021/0023 append submesh / extra vertex tables before MDLS.
    const size_t scanLimit = std::min (startOffset + 256, mdlsOffset > sizeof (uint32_t) * 2 ? mdlsOffset - sizeof (uint32_t) * 2 : 0);
    std::optional<PuppetMeshBlock> bestFallback;

    for (size_t offset = startOffset; offset < scanLimit; offset++) {
	uint32_t candidateVertexBytes = 0;
	std::memcpy (&candidateVertexBytes, data.data () + offset, sizeof (uint32_t));
	const size_t verticesOffset = offset + sizeof (uint32_t);
	const size_t indexLengthOffset = verticesOffset + candidateVertexBytes;

	if (candidateVertexBytes < 52 || indexLengthOffset + sizeof (uint32_t) > mdlsOffset) {
	    continue;
	}

	uint32_t candidateIndexBytes = 0;
	std::memcpy (&candidateIndexBytes, data.data () + indexLengthOffset, sizeof (uint32_t));
	const size_t indicesOffset = indexLengthOffset + sizeof (uint32_t);

	if (candidateIndexBytes == 0 || candidateIndexBytes % (sizeof (uint16_t) * 3) != 0) {
	    continue;
	}

	if (indicesOffset + candidateIndexBytes > mdlsOffset) {
	    continue;
	}

	// Determine stride (52 for MDLV0016, 80 for MDLV0019/0021/0023) using vertex flag and max index
	const size_t indexCount = candidateIndexBytes / sizeof (uint16_t);
	uint16_t maxIdx = 0;
	for (size_t i = 0; i < indexCount; i++) {
	    uint16_t idx = 0;
	    std::memcpy (&idx, data.data () + indicesOffset + i * sizeof (uint16_t), sizeof (uint16_t));
	    if (idx > maxIdx) {
		maxIdx = idx;
	    }
	}
	const size_t minVerts = static_cast<size_t> (maxIdx) + 1;

	uint32_t vflag = 0;
	if (offset >= sizeof (uint32_t)) {
	    std::memcpy (&vflag, data.data () + offset - sizeof (uint32_t), sizeof (uint32_t));
	}

	size_t stride = 0;
	if (vflag == 0x01800009u && candidateVertexBytes % 52 == 0 && (candidateVertexBytes / 52) >= minVerts) {
	    stride = 52;
	} else if (vflag == 0x0180000fu && candidateVertexBytes % 80 == 0 && (candidateVertexBytes / 80) >= minVerts) {
	    stride = 80;
	} else if (minVerts > 0 && candidateVertexBytes == minVerts * 52) {
	    stride = 52;
	} else if (minVerts > 0 && candidateVertexBytes == minVerts * 80) {
	    stride = 80;
	} else if (candidateVertexBytes % 80 == 0 && (candidateVertexBytes / 80) >= minVerts) {
	    stride = 80;
	} else if (candidateVertexBytes % 52 == 0 && (candidateVertexBytes / 52) >= minVerts) {
	    stride = 52;
	} else {
	    continue;
	}

	// Sanity-check first vertex position & UV are finite floats
	float vx = 0.0f, vy = 0.0f, vz = 0.0f, vu = 0.0f, vv = 0.0f;
	const size_t uvOff = (stride == 52) ? 44 : 72;
	std::memcpy (&vx, data.data () + verticesOffset + 0, sizeof (float));
	std::memcpy (&vy, data.data () + verticesOffset + 4, sizeof (float));
	std::memcpy (&vz, data.data () + verticesOffset + 8, sizeof (float));
	std::memcpy (&vu, data.data () + verticesOffset + uvOff, sizeof (float));
	std::memcpy (&vv, data.data () + verticesOffset + uvOff + 4, sizeof (float));
	if (!std::isfinite (vx) || !std::isfinite (vy) || !std::isfinite (vz) || !std::isfinite (vu)
	    || !std::isfinite (vv)) {
	    continue;
	}

	PuppetMeshBlock block {
	    .headerOffset = offset,
	    .verticesOffset = verticesOffset,
	    .vertexBytes = candidateVertexBytes,
	    .indexBytes = candidateIndexBytes,
	    .vertexStride = stride,
	};

	const bool exactEnd = (indicesOffset + candidateIndexBytes == mdlsOffset);
	const bool knownFlag = (vflag == 0x01800009u || vflag == 0x0180000fu);
	if (exactEnd || knownFlag) {
	    return block;
	}
	if (!bestFallback.has_value ()) {
	    bestFallback = block;
	}
    }

    return bestFallback;
}

float lerpAngle (float a, float b, float t) {
    float diff = std::fmod (b - a + glm::pi<float> (), glm::two_pi<float> ());
    if (diff < 0.0f) {
	diff += glm::two_pi<float> ();
    }
    diff -= glm::pi<float> ();
    return a + diff * t;
}

glm::mat4 composeBoneTRS (const glm::vec3& pos, const glm::vec3& rot, const glm::vec3& scale) {
    glm::mat4 m (1.0f);
    m = glm::translate (m, pos);
    if (rot.z != 0.0f) {
	m = glm::rotate (m, rot.z, glm::vec3 (0.0f, 0.0f, 1.0f));
    }
    if (rot.y != 0.0f) {
	m = glm::rotate (m, rot.y, glm::vec3 (0.0f, 1.0f, 0.0f));
    }
    if (rot.x != 0.0f) {
	m = glm::rotate (m, rot.x, glm::vec3 (1.0f, 0.0f, 0.0f));
    }
    m = glm::scale (m, scale);
    return m;
}
}

CImage::ResolvedTransform CImage::localTransform (const Object& object) {
    glm::vec3 origin = object.origin->value->getVec3 ();
    glm::vec3 scale = glm::vec3 (1.0f);
    float angle = 0.0f;

    if (object.is<Image> ()) {
	const auto* image = object.as<Image> ();
	scale = image->scale->value->getVec3 ();
	angle = image->angles->value->getVec3 ().z;
    } else if (object.is<Text> ()) {
	const auto* text = object.as<Text> ();
	scale = text->scale->value->getVec3 ();
    } else {
	scale = object.groupScale->value->getVec3 ();
	angle = object.groupAngles->value->getVec3 ().z;
    }

    return { origin, scale, angle };
}

CImage::ResolvedTransform CImage::resolveTransform (const Object& object) const {
    constexpr int kMaxParentDepth = 32;

    // Walk up the parent chain leaf-first, bounded by kMaxParentDepth to guard
    // against cycles. chain[0] is the requested object; the last entry is the root.
    const Object* chain[kMaxParentDepth + 1];
    int count = 0;
    const Object* current = &object;
    chain[count++] = current;

    while (current->parent.has_value ()) {
	if (count > kMaxParentDepth) {
	    sLog.error ("Parent transform chain is too deep; possible cycle at object id=", current->id);
	    break;
	}
	const auto* parentObject = this->getScene ().getObject (current->parent.value ());
	if (parentObject == nullptr) {
	    break;
	}
	current = &parentObject->getObject ();
	chain[count++] = current;
    }

    // Accumulate top-down: the root's local transform is already its resolved
    // transform, then fold each child onto its already-resolved parent.
    ResolvedTransform resolved = localTransform (*chain[count - 1]);
    for (int i = count - 2; i >= 0; --i) {
	ResolvedTransform local = localTransform (*chain[i]);
	const glm::vec2 offset
	    = rotateVec2 ({ local.origin.x * resolved.scale.x, local.origin.y * resolved.scale.y }, resolved.angle);
	local.origin.x = resolved.origin.x + offset.x;
	local.origin.y = resolved.origin.y + offset.y;
	local.origin.z = resolved.origin.z + local.origin.z * resolved.scale.z;
	resolved = { local.origin, local.scale * resolved.scale, local.angle + resolved.angle };
    }

    return resolved;
}

CImage::CImage (Wallpapers::CScene& scene, const Image& image) :
    CObject (scene, image), CRenderable (scene, image, *image.model->material), ScriptableObject (scene, image),
    m_sceneSpacePosition (GL_NONE), m_copySpacePosition (GL_NONE), m_passSpacePosition (GL_NONE),
    m_texcoordCopy (GL_NONE), m_texcoordPass (GL_NONE), m_modelViewProjectionScreen (),
    m_modelViewProjectionPass (glm::mat4 (1.0)), m_modelViewProjectionCopy (), m_modelViewProjectionScreenInverse (),
    m_modelViewProjectionPassInverse (glm::inverse (m_modelViewProjectionPass)), m_modelViewProjectionCopyInverse (),
    m_modelMatrix (), m_viewProjectionMatrix (), m_image (image), m_pos (), m_initialized (false) {
    // register any properties in use on this object
    this->registerProperty ("origin", *image.origin->value);
    this->registerProperty ("scale", *image.scale->value);
    this->registerProperty ("angles", *image.angles->value);
    this->registerProperty ("visible", *image.visible->value);
    this->registerProperty ("alpha", *image.alpha->value);
    this->registerProperty ("color", *image.color->value);
    this->registerProperty ("parallaxDepth", *image.parallaxDepth->value);

    // Register effect visibility & shader constant scripts so thisLayer/thisObject bind properly
    for (const auto& eff : image.effects) {
	if (eff->visible && eff->visible->value && eff->visible->value->getScriptSource ().has_value ()) {
	    scene.getScriptEngine ().queueEffectScript (
		"effect." + std::to_string (image.id) + "." + eff->name + ".visible", *eff->visible->value, *this,
		eff.get ()
	    );
	}
	for (const auto& passOvr : eff->passOverrides) {
	    for (const auto& [constName, setting] : passOvr->constants) {
		if (setting && setting->value && setting->value->getScriptSource ().has_value ()) {
		    scene.getScriptEngine ().queueEffectScript (
			"effect." + std::to_string (image.id) + "." + eff->name + "." + constName, *setting->value,
			*this, eff.get ()
		    );
		}
	    }
	}
    }

    // get scene width and height to calculate positions
    auto scene_width = static_cast<float> (scene.getWidth ());
    auto scene_height = static_cast<float> (scene.getHeight ());

    const auto transform = this->resolveTransform (this->getImage ());
    glm::vec3 origin = transform.origin;
    glm::vec2 size = this->getSize ();
    glm::vec3 scale = transform.scale;

    this->detectTexture ();

    // detect texture (if any)
    if (this->m_texture == nullptr) {
	if (this->m_image.model->solidlayer && size.x == 0.0f && size.y == 0.0f) {
	    size.x = scene_width;
	    size.y = scene_height;
	}
	// if (this->m_image->isSolid ()) // layer receives cursor events:
	// https://docs.wallpaperengine.io/en/scene/scenescript/reference/event/cursor.html same applies to effects
	// TODO: create a dummy texture of correct size, fbo constructors should be enough, but this should be properly
	// handled
	this->m_texture = std::make_shared<CFBO> (
	    "", TextureFormat_ARGB8888, TextureFlags_NoFlags, 1, size.x, size.y, size.x, size.y
	);
    }

    // If the wallpaper doesn't specify a size, fall back to the texture or model dimensions
    if ((size.x == 0.0f || size.y == 0.0f) && this->m_texture != nullptr) {
	size.x = static_cast<float> (this->m_texture->getRealWidth ());
	size.y = static_cast<float> (this->m_texture->getRealHeight ());
    } else if (
	(size.x == 0.0f || size.y == 0.0f) && this->getImage ().model->width.has_value ()
	&& this->getImage ().model->height.has_value ()
    ) {
	size.x = static_cast<float> (this->getImage ().model->width.value ());
	size.y = static_cast<float> (this->getImage ().model->height.value ());
    }

    // fullscreen layers should use the whole projection's size
    // TODO: WHAT SHOULD AUTOSIZE DO?
    if (this->getImage ().model->fullscreen) {
	size = { scene_width, scene_height };
	origin = { scene_width / 2, scene_height / 2, 0 };

	// TODO: CHANGE ALIGNMENT TOO?
    }
    this->m_size = size;

    glm::vec2 scaledSize = size * glm::vec2 (scale);

    // calculate the center and shift from there
    this->m_pos.x = origin.x - (scaledSize.x / 2);
    this->m_pos.w = origin.y + (scaledSize.y / 2);
    this->m_pos.z = origin.x + (scaledSize.x / 2);
    this->m_pos.y = origin.y - (scaledSize.y / 2);

    if (this->getImage ().alignment.find ("top") != std::string::npos) {
	this->m_pos.y -= scaledSize.y / 2;
	this->m_pos.w -= scaledSize.y / 2;
    } else if (this->getImage ().alignment.find ("bottom") != std::string::npos) {
	this->m_pos.y += scaledSize.y / 2;
	this->m_pos.w += scaledSize.y / 2;
    }

    if (this->getImage ().alignment.find ("left") != std::string::npos) {
	this->m_pos.x += scaledSize.x / 2;
	this->m_pos.z += scaledSize.x / 2;
    } else if (this->getImage ().alignment.find ("right") != std::string::npos) {
	this->m_pos.x -= scaledSize.x / 2;
	this->m_pos.z -= scaledSize.x / 2;
    }

    // wallpaper engine
    const bool useOrthoCoords = scene.getCamera ().isOrthogonal () || this->getImage ().model->fullscreen;
    if (useOrthoCoords) {
	this->m_pos.x -= scene_width / 2;
	this->m_pos.y = scene_height / 2 - this->m_pos.y;
	this->m_pos.z -= scene_width / 2;
	this->m_pos.w = scene_height / 2 - this->m_pos.w;
	this->m_sceneZ = 0.0f;
    } else {
	this->m_sceneZ = origin.z;
    }

    // Allocate ping-pong composite FBOs lazily: plain single-pass layers without effects,
    // blending, passthrough, or downstream dependencies render straight to _rt_FullFrameBuffer.
    const auto& debug = scene.getContext ().getApp ().getContext ().settings.render.debug;
    const int selfId = this->getImage ().id;
    bool referencedByDependency = false;
    for (const auto& obj : scene.getScene ().objects) {
	if (obj->id == selfId) {
	    continue;
	}
	if (std::find (obj->dependencies.begin (), obj->dependencies.end (), selfId) != obj->dependencies.end ()) {
	    referencedByDependency = true;
	    break;
	}
    }

    const bool needsPingPongFBOs = referencedByDependency || !this->m_image.effects.empty ()
	|| this->m_image.colorBlendMode->value->getInt () > 0 || this->m_image.model->material->passes.size () > 1
	|| this->m_image.model->passthrough || (debug.noSolidFinal && this->getImage ().model->solidlayer);

    if (needsPingPongFBOs) {
	this->ensurePingPongFBOs ();
    }

    // build a list of vertices, these might need some change later (or maybe invert the camera)
    GLfloat sceneSpacePosition[] = { this->m_pos.x, this->m_pos.y, this->m_sceneZ, this->m_pos.x, this->m_pos.w,
				     this->m_sceneZ, this->m_pos.z, this->m_pos.y, this->m_sceneZ, this->m_pos.z,
				     this->m_pos.y, this->m_sceneZ, this->m_pos.x, this->m_pos.w, this->m_sceneZ,
				     this->m_pos.z, this->m_pos.w, this->m_sceneZ };

    float width = 1.0f;
    float height = 1.0f;

    if (this->getTexture ()->isAnimated ()) {
	// animated images use different coordinates as they're essentially a texture atlas
	width = static_cast<float> (this->getTexture ()->getRealWidth ())
	    / static_cast<float> (this->getTexture ()->getTextureWidth (0));
	height = static_cast<float> (this->getTexture ()->getRealHeight ())
	    / static_cast<float> (this->getTexture ()->getTextureHeight (0));
    }
    // calculate the correct texCoord limits for the texture based on the texture screen size and real size
    else if (
	this->getTexture () != nullptr
	&& (this->getTexture ()->getTextureWidth (0) != this->getTexture ()->getRealWidth ()
	    || this->getTexture ()->getTextureHeight (0) != this->getTexture ()->getRealHeight ())
    ) {
	// Account for padding in non-power-of-two textures: clamp UVs to the real content
	width = static_cast<float> (this->getTexture ()->getRealWidth ())
	    / static_cast<float> (this->getTexture ()->getTextureWidth (0));
	height = static_cast<float> (this->getTexture ()->getRealHeight ())
	    / static_cast<float> (this->getTexture ()->getTextureHeight (0));
    }

    // TODO: RECALCULATE THESE POSITIONS FOR PASSTHROUGH SO THEY TAKE THE RIGHT PART OF THE TEXTURE
    float x = 0.0f;
    float y = 0.0f;

    if (this->getTexture ()->isAnimated ()) {
	// animations should be copied completely
	x = 0.0f;
	y = 0.0f;
	width = 1.0f;
	height = 1.0f;
    }

    GLfloat realWidth = size.x;
    GLfloat realHeight = size.y;
    GLfloat realX = 0.0;
    GLfloat realY = 0.0;

    if (this->getImage ().model->passthrough) {
	// Passthrough shaders fill the destination FBO from texcoords and sample the scene using positions.
	// Keep the destination quad full-screen in local FBO space, but pass scene-space positions through.
	x = 0.0f;
	y = 0.0f;
	width = 1.0f;
	height = 1.0f;
	realX = this->m_pos.x;
	realY = this->m_pos.w;
	realWidth = this->m_pos.z;
	realHeight = this->m_pos.y;

	if (this->getImage ().model->fullscreen) {
	    realX = -1.0;
	    realY = -1.0;
	    realWidth = 1.0;
	    realHeight = 1.0;
	}
    }

    GLfloat texcoordCopy[] = { x, height, x, y, width, height, width, height, x, y, width, y };

    GLfloat copySpacePosition[] = { realX,     realHeight, 0.0f, realX, realY, 0.0f, realWidth, realHeight, 0.0f,
				    realWidth, realHeight, 0.0f, realX, realY, 0.0f, realWidth, realY,      0.0f };

    GLfloat texcoordPass[] = { 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f };

    GLfloat passSpacePosition[]
	= { -1.0, 1.0, 0.0f, -1.0, -1.0, 0.0f, 1.0, 1.0, 0.0f, 1.0, 1.0, 0.0f, -1.0, -1.0, 0.0f, 1.0, -1.0, 0.0f };

    // bind vertex list to the openGL buffers
    glGenBuffers (1, &this->m_sceneSpacePosition);
    glBindBuffer (GL_ARRAY_BUFFER, this->m_sceneSpacePosition);
    glBufferData (GL_ARRAY_BUFFER, sizeof (sceneSpacePosition), sceneSpacePosition, GL_STATIC_DRAW);

    glGenBuffers (1, &this->m_copySpacePosition);
    glBindBuffer (GL_ARRAY_BUFFER, this->m_copySpacePosition);
    glBufferData (GL_ARRAY_BUFFER, sizeof (copySpacePosition), copySpacePosition, GL_STATIC_DRAW);

    // bind pass' vertex list to the openGL buffers
    glGenBuffers (1, &this->m_passSpacePosition);
    glBindBuffer (GL_ARRAY_BUFFER, this->m_passSpacePosition);
    glBufferData (GL_ARRAY_BUFFER, sizeof (passSpacePosition), passSpacePosition, GL_STATIC_DRAW);

    glGenBuffers (1, &this->m_texcoordCopy);
    glBindBuffer (GL_ARRAY_BUFFER, this->m_texcoordCopy);
    glBufferData (GL_ARRAY_BUFFER, sizeof (texcoordCopy), texcoordCopy, GL_STATIC_DRAW);

    glGenBuffers (1, &this->m_texcoordPass);
    glBindBuffer (GL_ARRAY_BUFFER, this->m_texcoordPass);
    glBufferData (GL_ARRAY_BUFFER, sizeof (texcoordPass), texcoordPass, GL_STATIC_DRAW);

    this->m_hasPuppetMesh = this->loadPuppetMesh (size);

    // compute the center of the image in scene space for rotation
    this->m_sceneCenter
	= glm::vec3 ((this->m_pos.x + this->m_pos.z) / 2.0f, (this->m_pos.y + this->m_pos.w) / 2.0f, this->m_sceneZ);

    if (this->getImage ().model->fullscreen && !this->getScene ().getCamera ().isOrthogonal ()) {
	this->m_modelViewProjectionScreen = glm::ortho<float> (
	    -scene_width / 2.0f, scene_width / 2.0f, -scene_height / 2.0f, scene_height / 2.0f
	);
    } else {
	this->m_modelViewProjectionScreen
	    = this->getScene ().getCamera ().getProjection () * this->getScene ().getCamera ().getLookAt ();
    }

    if (this->getImage ().model->passthrough) {
	this->m_modelViewProjectionCopy = this->m_modelViewProjectionScreen;
    } else {
	this->m_modelViewProjectionCopy = glm::ortho<float> (0.0, size.x, 0.0, size.y);
    }
    this->m_modelViewProjectionCopyInverse = glm::inverse (this->m_modelViewProjectionCopy);
    this->m_modelMatrix = glm::ortho<float> (0.0, size.x, 0.0, size.y);
    this->m_viewProjectionMatrix = glm::mat4 (1.0);

    // ensure the input texture is marked as used
    // this makes video playback start if it's not already
    this->m_texture->incrementUsageCount ();
}

CImage::~CImage () {
    this->m_texture->decrementUsageCount ();

    // delete passes first as they depend on the image's data
    for (auto* pass : this->m_passes) {
	delete pass;
    }

    this->m_passes.clear ();

    // free any gl resources
    glDeleteBuffers (1, &this->m_sceneSpacePosition);
    glDeleteBuffers (1, &this->m_copySpacePosition);
    glDeleteBuffers (1, &this->m_passSpacePosition);
    glDeleteBuffers (1, &this->m_texcoordCopy);
    glDeleteBuffers (1, &this->m_texcoordPass);
    if (this->m_puppetSpacePosition != GL_NONE) {
	glDeleteBuffers (1, &this->m_puppetSpacePosition);
    }
    if (this->m_puppetTexCoord != GL_NONE) {
	glDeleteBuffers (1, &this->m_puppetTexCoord);
    }
    if (this->m_puppetIndices != GL_NONE) {
	glDeleteBuffers (1, &this->m_puppetIndices);
    }
}

bool CImage::loadPuppetMesh (const glm::vec2& size) {
    if (!this->getImage ().model->puppet.has_value ()) {
	return false;
    }

    try {
	const auto stream = this->getScene ().getScene ().project.assetLocator->read (*this->getImage ().model->puppet);
	std::vector<char> data { std::istreambuf_iterator<char> (*stream), std::istreambuf_iterator<char> () };

	constexpr size_t markerSize = 9;
	if (data.size () < markerSize || std::memcmp (data.data (), "MDLV", 4) != 0) {
	    sLog.error ("Invalid puppet model header in ", *this->getImage ().model->puppet);
	    return false;
	}

	const std::string puppetVersion (data.data (), 8);

	auto findTag = [&data] (const char* tag, size_t from) -> size_t {
	    const size_t tagLen = std::strlen (tag);
	    for (size_t offset = from; offset + tagLen < data.size (); offset++) {
		if (std::memcmp (data.data () + offset, tag, tagLen) == 0) {
		    return offset;
		}
	    }
	    return data.size ();
	};

	const size_t mdlsOffset = findTag ("MDLS", markerSize);
	const size_t mdlaOffset = findTag ("MDLA", mdlsOffset < data.size () ? mdlsOffset + 4 : markerSize);

	// Skip past header + material string so we scan cleanly for mesh block
	size_t scanStart = markerSize + 12;
	if (scanStart < mdlsOffset) {
	    (void) readCString (data, scanStart);
	} else {
	    scanStart = markerSize;
	}

	const auto meshBlock = findPuppetMeshBlock (data, scanStart, mdlsOffset);
	if (!meshBlock.has_value ()) {
	    sLog.error ("Could not find a usable MDLV mesh block in ", *this->getImage ().model->puppet);
	    return false;
	}

	const size_t vertexStride = meshBlock->vertexStride;
	const size_t vertexCount = meshBlock->vertexBytes / vertexStride;
	const size_t verticesOffset = meshBlock->verticesOffset;
	const size_t indicesOffset = verticesOffset + meshBlock->vertexBytes + sizeof (uint32_t);
	const size_t indexCount = meshBlock->indexBytes / sizeof (uint16_t);

	const size_t boneIdxOffset = (vertexStride == 52) ? 12 : 40;
	const size_t boneWeightOffset = (vertexStride == 52) ? 28 : 56;
	const size_t uvOffset = (vertexStride == 52) ? 44 : 72;

	std::vector<GLfloat> texcoords;
	std::vector<GLushort> indices;

	this->m_puppetRawPositions.clear ();
	this->m_puppetBoneIndices.clear ();
	this->m_puppetBoneWeights.clear ();
	this->m_puppetRawPositions.reserve (vertexCount * 3);
	this->m_puppetBoneIndices.reserve (vertexCount);
	this->m_puppetBoneWeights.reserve (vertexCount);
	texcoords.reserve (vertexCount * 2);
	indices.reserve (indexCount);

	for (size_t index = 0; index < vertexCount; index++) {
	    const size_t vo = verticesOffset + index * vertexStride;
	    float x = 0.0f, y = 0.0f, z = 0.0f, u = 0.0f, v = 0.0f;
	    uint32_t bi[4] = { 0, 0, 0, 0 };
	    float bw[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

	    std::memcpy (&x, data.data () + vo + 0, sizeof (float));
	    std::memcpy (&y, data.data () + vo + 4, sizeof (float));
	    std::memcpy (&z, data.data () + vo + 8, sizeof (float));
	    std::memcpy (bi, data.data () + vo + boneIdxOffset, sizeof (bi));
	    std::memcpy (bw, data.data () + vo + boneWeightOffset, sizeof (bw));
	    std::memcpy (&u, data.data () + vo + uvOffset, sizeof (float));
	    std::memcpy (&v, data.data () + vo + uvOffset + 4, sizeof (float));

	    this->m_puppetRawPositions.push_back (x);
	    this->m_puppetRawPositions.push_back (y);
	    this->m_puppetRawPositions.push_back (z);
	    this->m_puppetBoneIndices.emplace_back (bi[0], bi[1], bi[2], bi[3]);
	    this->m_puppetBoneWeights.emplace_back (bw[0], bw[1], bw[2], bw[3]);
	    texcoords.push_back (u);
	    texcoords.push_back (v);
	}

	for (size_t index = 0; index < indexCount; index++) {
	    uint16_t value = 0;
	    std::memcpy (&value, data.data () + indicesOffset + index * sizeof (uint16_t), sizeof (uint16_t));
	    if (value >= vertexCount) {
		sLog.error ("Invalid puppet mesh index ", value, " in ", *this->getImage ().model->puppet);
		return false;
	    }
	    indices.push_back (value);
	}

	// Parse MDLS skeleton chunk (if present)
	this->m_puppetBones.clear ();
	if (mdlsOffset + markerSize < data.size ()) {
	    size_t pos = mdlsOffset;
	    (void) readCString (data, pos); // e.g. MDLS0002
	    uint32_t sectionEnd = 0;
	    uint32_t numBones = 0;
	    if (readPOD (data, pos, sectionEnd) && readPOD (data, pos, numBones) && numBones < 4096) {
		this->m_puppetBones.resize (numBones);
		for (uint32_t b = 0; b < numBones; b++) {
		    auto& bone = this->m_puppetBones[b];
		    bone.name = readCString (data, pos);
		    uint32_t unk = 0;
		    int32_t parent = -1;
		    uint32_t matSize = 0;
		    if (!readPOD (data, pos, unk) || !readPOD (data, pos, parent) || !readPOD (data, pos, matSize)) {
			this->m_puppetBones.clear ();
			break;
		    }
		    bone.parent = parent;
		    if (matSize == 64 && pos + 64 <= data.size ()) {
			float m[16];
			std::memcpy (m, data.data () + pos, 64);
			bone.localBind = glm::make_mat4 (m);
		    }
		    pos += matSize;
		    (void) readCString (data, pos); // JSON constraints
		}

		// Compute world bind & inverse bind matrices (supports arbitrary bone parent order)
		std::vector<glm::mat4> worldBind (this->m_puppetBones.size (), glm::mat4 (1.0f));
		std::vector<bool> resolved (this->m_puppetBones.size (), false);
		std::function<glm::mat4 (size_t, int)> resolveBind = [&] (size_t idx, int depth) -> glm::mat4 {
		    if (idx >= this->m_puppetBones.size () || depth > 128) {
			return glm::mat4 (1.0f);
		    }
		    if (resolved[idx]) {
			return worldBind[idx];
		    }
		    const int parentIdx = this->m_puppetBones[idx].parent;
		    if (parentIdx >= 0 && static_cast<size_t> (parentIdx) < this->m_puppetBones.size ()
			&& static_cast<size_t> (parentIdx) != idx) {
			worldBind[idx] = resolveBind (static_cast<size_t> (parentIdx), depth + 1)
			    * this->m_puppetBones[idx].localBind;
		    } else {
			worldBind[idx] = this->m_puppetBones[idx].localBind;
		    }
		    resolved[idx] = true;
		    return worldBind[idx];
		};

		for (size_t b = 0; b < this->m_puppetBones.size (); b++) {
		    const glm::mat4 wb = resolveBind (b, 0);
		    this->m_puppetBones[b].invBind = glm::inverse (wb);
		}
	    }
	}

	// Parse MDLA animations chunk (if present)
	this->m_puppetAnimations.clear ();
	if (mdlaOffset + markerSize < data.size () && !this->m_puppetBones.empty ()) {
	    size_t pos = mdlaOffset;
	    const std::string mdlaMagic = readCString (data, pos); // MDLA0003 / MDLA0005 / MDLA0006
	    int mdlaVersion = 3;
	    if (mdlaMagic.size () >= 8 && mdlaMagic.rfind ("MDLA", 0) == 0) {
		try {
		    mdlaVersion = std::stoi (mdlaMagic.substr (4));
		} catch (...) {
		    mdlaVersion = 3;
		}
	    }
	    const size_t animTrailerBytes = (mdlaVersion >= 6) ? 35 : ((mdlaVersion == 5) ? 34 : 9);
	    uint32_t sectionEnd = 0;
	    uint32_t numAnims = 0;
	    if (readPOD (data, pos, sectionEnd) && readPOD (data, pos, numAnims) && numAnims < 512) {
		this->m_puppetAnimations.reserve (numAnims);
		for (uint32_t a = 0; a < numAnims; a++) {
		    PuppetAnimation anim;
		    uint32_t aid = 0, aunk = 0;
		    if (!readPOD (data, pos, aid) || !readPOD (data, pos, aunk)) {
			break;
		    }
		    anim.id = static_cast<int> (aid);
		    anim.name = readCString (data, pos);
		    anim.mode = readCString (data, pos);

		    float fps = 30.0f;
		    uint32_t numFrames = 0, aunk2 = 0, numAnimBones = 0;
		    if (!readPOD (data, pos, fps) || !readPOD (data, pos, numFrames) || !readPOD (data, pos, aunk2)
			|| !readPOD (data, pos, numAnimBones)) {
			break;
		    }
		    anim.fps = (fps > 0.0f) ? fps : 30.0f;
		    anim.numFrames = numFrames;
		    anim.boneFrames.resize (numAnimBones);

		    bool animOk = true;
		    for (uint32_t b = 0; b < numAnimBones; b++) {
			uint32_t bunk0 = 0, byteSize = 0;
			if (!readPOD (data, pos, bunk0) || !readPOD (data, pos, byteSize)
			    || pos + byteSize > data.size ()) {
			    animOk = false;
			    break;
			}
			const size_t frameCount = byteSize / 36;
			anim.boneFrames[b].resize (frameCount);
			for (size_t f = 0; f < frameCount; f++) {
			    float vals[9];
			    std::memcpy (vals, data.data () + pos + f * 36, 36);
			    anim.boneFrames[b][f] = PuppetKeyframe {
				.pos = { vals[0], vals[1], vals[2] },
				.rot = { vals[3], vals[4], vals[5] },
				.scale = { vals[6], vals[7], vals[8] },
			    };
			}
			pos += byteSize;
		    }
		    if (!animOk) {
			break;
		    }

		    // Skip version-specific trailer between animations (9B in MDLA0003, 34B in MDLA0005, 35B in MDLA0006)
		    if (pos + animTrailerBytes <= data.size ()) {
			pos += animTrailerBytes;
		    }

		    this->m_puppetAnimations.push_back (std::move (anim));
		}
	    }
	}

	// Build runtime animation layer states from scene.json animationLayers
	this->m_puppetLayers.clear ();
	for (const auto& layer : this->m_image.animationLayers) {
	    PuppetLayerState st;
	    st.id = layer->id;
	    st.name = layer->name;
	    st.additive = layer->additive;
	    st.animationId = layer->animation ? layer->animation->value->getInt () : -1;
	    st.visible = layer->visible ? layer->visible->value->getBool () : false;
	    st.rate = layer->rate ? layer->rate->value->getFloat () : 1.0f;
	    st.blend = layer->blend ? layer->blend->value->getFloat () : 1.0f;
	    st.playing = st.visible;
	    st.source = layer.get ();
	    for (size_t ai = 0; ai < this->m_puppetAnimations.size (); ai++) {
		if (this->m_puppetAnimations[ai].id == st.animationId) {
		    st.animIndex = static_cast<int> (ai);
		    break;
		}
	    }
	    this->m_puppetLayers.push_back (std::move (st));
	}

	// If puppet has animations in .mdl but scene.json gave no animationLayers, play the first animation
	if (this->m_puppetLayers.empty () && !this->m_puppetAnimations.empty ()) {
	    PuppetLayerState st;
	    st.id = 0;
	    st.name = this->m_puppetAnimations[0].name;
	    st.animationId = this->m_puppetAnimations[0].id;
	    st.animIndex = 0;
	    st.visible = true;
	    st.playing = true;
	    st.rate = 1.0f;
	    st.blend = 1.0f;
	    this->m_puppetLayers.push_back (std::move (st));
	}

	this->updatePuppetPositionBuffer (size);

	glGenBuffers (1, &this->m_puppetTexCoord);
	glBindBuffer (GL_ARRAY_BUFFER, this->m_puppetTexCoord);
	glBufferData (GL_ARRAY_BUFFER, texcoords.size () * sizeof (GLfloat), texcoords.data (), GL_STATIC_DRAW);

	glGenBuffers (1, &this->m_puppetIndices);
	glBindBuffer (GL_ELEMENT_ARRAY_BUFFER, this->m_puppetIndices);
	glBufferData (GL_ELEMENT_ARRAY_BUFFER, indices.size () * sizeof (GLushort), indices.data (), GL_STATIC_DRAW);

	this->m_puppetIndexCount = static_cast<GLsizei> (indices.size ());
	sLog.out (
	    "Loaded puppet mesh ", *this->getImage ().model->puppet, " version=", puppetVersion,
	    " stride=", vertexStride, " vertices=", vertexCount, " indices=", this->m_puppetIndexCount,
	    " bones=", this->m_puppetBones.size (), " anims=", this->m_puppetAnimations.size ()
	);

	return true;
    } catch (const std::exception& ex) {
	sLog.error ("Could not load puppet mesh ", *this->getImage ().model->puppet, ": ", ex.what ());
	return false;
    }
}

void CImage::updatePuppetAnimation (float dt) {
    if (!this->m_hasPuppetMesh || this->m_puppetBones.empty () || this->m_puppetAnimations.empty ()
	|| this->m_puppetLayers.empty ()) {
	return;
    }

    const size_t numBones = this->m_puppetBones.size ();

    // Advance layer frames
    bool anyActive = false;
    for (auto& layer : this->m_puppetLayers) {
	if (layer.animIndex < 0 || static_cast<size_t> (layer.animIndex) >= this->m_puppetAnimations.size ()) {
	    continue;
	}
	if (!layer.visible || layer.blend <= 0.0f) {
	    continue;
	}
	anyActive = true;
	const auto& anim = this->m_puppetAnimations[static_cast<size_t> (layer.animIndex)];
	const float maxFrame = (anim.numFrames > 1) ? static_cast<float> (anim.numFrames - 1) : 0.0f;
	if (layer.playing && maxFrame > 0.0f && dt > 0.0f) {
	    layer.frame += dt * anim.fps * layer.rate;
	    if (anim.mode == "single") {
		if (layer.frame >= maxFrame) {
		    layer.frame = maxFrame;
		    layer.playing = false;
		} else if (layer.frame < 0.0f) {
		    layer.frame = 0.0f;
		    layer.playing = false;
		}
	    } else if (anim.mode == "mirror") {
		const float period = maxFrame * 2.0f;
		layer.frame = std::fmod (layer.frame, period);
		if (layer.frame < 0.0f) {
		    layer.frame += period;
		}
	    } else {
		layer.frame = std::fmod (layer.frame, maxFrame);
		if (layer.frame < 0.0f) {
		    layer.frame += maxFrame;
		}
	    }
	}
    }

    if (!anyActive) {
	return;
    }

    // Evaluate blended local bone transforms
    std::vector<glm::mat4> localAnim (numBones, glm::mat4 (1.0f));
    for (size_t b = 0; b < numBones; b++) {
	glm::vec3 blendedPos (0.0f);
	glm::vec3 blendedRot (0.0f);
	glm::vec3 blendedScale (0.0f);
	float weightSum = 0.0f;
	glm::vec3 addPos (0.0f);
	glm::vec3 addRot (0.0f);

	for (const auto& layer : this->m_puppetLayers) {
	    if (!layer.visible || layer.blend <= 0.0f || layer.animIndex < 0) {
		continue;
	    }
	    const auto& anim = this->m_puppetAnimations[static_cast<size_t> (layer.animIndex)];
	    if (b >= anim.boneFrames.size () || anim.boneFrames[b].empty ()) {
		continue;
	    }

	    const auto& keys = anim.boneFrames[b];
	    const float maxFrame = (anim.numFrames > 1) ? static_cast<float> (anim.numFrames - 1) : 0.0f;
	    float evalFrame = layer.frame;
	    if (anim.mode == "mirror" && maxFrame > 0.0f && evalFrame > maxFrame) {
		evalFrame = maxFrame * 2.0f - evalFrame;
	    }
	    evalFrame = std::clamp (evalFrame, 0.0f, static_cast<float> (keys.size () - 1));

	    const size_t f0 = static_cast<size_t> (std::floor (evalFrame));
	    const size_t f1 = std::min (f0 + 1, keys.size () - 1);
	    const float frac = evalFrame - static_cast<float> (f0);

	    const auto& k0 = keys[f0];
	    const auto& k1 = keys[f1];
	    const glm::vec3 pos = glm::mix (k0.pos, k1.pos, frac);
	    const glm::vec3 rot {
		lerpAngle (k0.rot.x, k1.rot.x, frac),
		lerpAngle (k0.rot.y, k1.rot.y, frac),
		lerpAngle (k0.rot.z, k1.rot.z, frac),
	    };
	    const glm::vec3 scale = glm::mix (k0.scale, k1.scale, frac);

	    if (layer.additive) {
		addPos += (pos - keys[0].pos) * layer.blend;
		addRot += (rot - keys[0].rot) * layer.blend;
	    } else {
		blendedPos += pos * layer.blend;
		blendedRot += rot * layer.blend;
		blendedScale += scale * layer.blend;
		weightSum += layer.blend;
	    }
	}

	if (weightSum > 0.0f) {
	    blendedPos = blendedPos / weightSum + addPos;
	    blendedRot = blendedRot / weightSum + addRot;
	    blendedScale = blendedScale / weightSum;
	    localAnim[b] = composeBoneTRS (blendedPos, blendedRot, blendedScale);
	} else {
	    localAnim[b] = this->m_puppetBones[b].localBind;
	}
    }

    // Propagate world bone matrices & compute skin matrices
    std::vector<glm::mat4> worldAnim (numBones, glm::mat4 (1.0f));
    std::vector<bool> resolved (numBones, false);
    std::function<glm::mat4 (size_t, int)> resolveAnim = [&] (size_t idx, int depth) -> glm::mat4 {
	if (idx >= numBones || depth > 128) {
	    return glm::mat4 (1.0f);
	}
	if (resolved[idx]) {
	    return worldAnim[idx];
	}
	const int parentIdx = this->m_puppetBones[idx].parent;
	if (parentIdx >= 0 && static_cast<size_t> (parentIdx) < numBones && static_cast<size_t> (parentIdx) != idx) {
	    worldAnim[idx] = resolveAnim (static_cast<size_t> (parentIdx), depth + 1) * localAnim[idx];
	} else {
	    worldAnim[idx] = localAnim[idx];
	}
	resolved[idx] = true;
	return worldAnim[idx];
    };

    std::vector<glm::mat4> skinMatrices (numBones);
    for (size_t b = 0; b < numBones; b++) {
	skinMatrices[b] = resolveAnim (b, 0) * this->m_puppetBones[b].invBind;
    }

    // CPU linear blend skinning
    const size_t vertexCount = this->m_puppetBoneIndices.size ();
    this->m_puppetSkinnedPositions.resize (vertexCount);
    for (size_t v = 0; v < vertexCount; v++) {
	const glm::vec4 restPos (
	    this->m_puppetRawPositions[v * 3 + 0],
	    this->m_puppetRawPositions[v * 3 + 1],
	    this->m_puppetRawPositions[v * 3 + 2],
	    1.0f
	);
	const auto& bi = this->m_puppetBoneIndices[v];
	const auto& bw = this->m_puppetBoneWeights[v];

	glm::vec3 skinned (0.0f);
	float totalW = 0.0f;
	for (int k = 0; k < 4; k++) {
	    const float w = bw[k];
	    const uint32_t idx = bi[k];
	    if (w > 0.0f && idx < numBones) {
		skinned += glm::vec3 (skinMatrices[idx] * restPos) * w;
		totalW += w;
	    }
	}
	this->m_puppetSkinnedPositions[v] = (totalW > 1e-5f) ? (skinned / totalW) : glm::vec3 (restPos);
    }

    this->updatePuppetPositionBuffer (this->m_size, &this->m_puppetSkinnedPositions);
}

void CImage::updatePuppetPositionBuffer (const glm::vec2& size, const std::vector<glm::vec3>* skinnedPositions) {
    if (this->m_puppetRawPositions.empty ()) {
	return;
    }

    std::vector<GLfloat> positions;
    positions.reserve (this->m_puppetRawPositions.size ());
    if (skinnedPositions != nullptr && skinnedPositions->size () * 3 == this->m_puppetRawPositions.size ()) {
	for (const auto& p : *skinnedPositions) {
	    positions.push_back (size.x / 2.0f + p.x);
	    positions.push_back (size.y / 2.0f - p.y);
	    positions.push_back (p.z);
	}
    } else {
	for (size_t index = 0; index + 2 < this->m_puppetRawPositions.size (); index += 3) {
	    positions.push_back (size.x / 2.0f + this->m_puppetRawPositions[index]);
	    positions.push_back (size.y / 2.0f - this->m_puppetRawPositions[index + 1]);
	    positions.push_back (this->m_puppetRawPositions[index + 2]);
	}
    }

    if (this->m_puppetSpacePosition == GL_NONE) {
	glGenBuffers (1, &this->m_puppetSpacePosition);
    }
    glBindBuffer (GL_ARRAY_BUFFER, this->m_puppetSpacePosition);
    glBufferData (GL_ARRAY_BUFFER, positions.size () * sizeof (GLfloat), positions.data (), GL_DYNAMIC_DRAW);
}

void CImage::setupPuppetGeometryCallback (Effects::CPass* pass) const {
    pass->setGeometryCallback (
	[this, pass] () {
	    const GLint position = glGetAttribLocation (pass->getProgramID (), "a_Position");
	    const GLint texCoord = glGetAttribLocation (pass->getProgramID (), "a_TexCoord");

	    if (position >= 0) {
		glEnableVertexAttribArray (position);
		glBindBuffer (GL_ARRAY_BUFFER, this->m_puppetSpacePosition);
		glVertexAttribPointer (position, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
	    }

	    if (texCoord >= 0) {
		glEnableVertexAttribArray (texCoord);
		glBindBuffer (GL_ARRAY_BUFFER, this->m_puppetTexCoord);
		glVertexAttribPointer (texCoord, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
	    }
	},
	[this] () {
	    GLint currentFramebuffer = 0;
	    glGetIntegerv (GL_DRAW_FRAMEBUFFER_BINDING, &currentFramebuffer);
	    if (currentFramebuffer != static_cast<GLint> (this->getScene ().getFBO ()->getFramebuffer ())) {
		GLfloat previousClearColor[4] = {};
		glGetFloatv (GL_COLOR_CLEAR_VALUE, previousClearColor);
		glClearColor (0.0f, 0.0f, 0.0f, 0.0f);
		glClear (GL_COLOR_BUFFER_BIT);
		glClearColor (
		    previousClearColor[0], previousClearColor[1], previousClearColor[2], previousClearColor[3]
		);
	    }
	    glBindBuffer (GL_ELEMENT_ARRAY_BUFFER, this->m_puppetIndices);
	    glDrawElements (GL_TRIANGLES, this->m_puppetIndexCount, GL_UNSIGNED_SHORT, nullptr);
	},
	[pass] () {
	    const GLint position = glGetAttribLocation (pass->getProgramID (), "a_Position");
	    const GLint texCoord = glGetAttribLocation (pass->getProgramID (), "a_TexCoord");

	    if (position >= 0) {
		glDisableVertexAttribArray (position);
	    }

	    if (texCoord >= 0) {
		glDisableVertexAttribArray (texCoord);
	    }
	}
    );
}

void CImage::setup () {
    // do not double-init stuff, that's bad!
    if (this->m_initialized) {
	return;
    }

    // TODO: CHECK ORDER OF THINGS, 2419444134'S ID 27 DEPENDS ON 104'S COMPOSITE_A WHEN OUR LAST RENDER IS ON
    // COMPOSITE_B
    // TODO: SUPPORT PASSTHROUGH (IT'S A SHADER)
    if (this->m_image.model->passthrough) {
	// passthrough images without effects are bad, do not draw them
	if (this->m_image.effects.empty ()) {
	    return;
	}
    }

    const auto& debug = this->getScene ().getContext ().getApp ().getContext ().settings.render.debug;

    // copy pass to the composite layer
    for (const auto& cur : this->getImage ().model->material->passes) {
	this->m_passes.push_back (
	    new CPass (*this, std::make_shared<FBOProvider> (this), *cur, std::nullopt, std::nullopt, std::nullopt)
	);
	this->m_passOwnerEffect.push_back (nullptr);
    }

    // prepare the passes list (build all effects so dynamic script visibility toggles work at runtime)
    if (!debug.baseOnly && !this->getImage ().effects.empty ()) {
	// generate the effects used by this material
	for (const auto& cur : this->m_image.effects) {
	    if (std::find (debug.skipEffects.begin (), debug.skipEffects.end (), static_cast<int> (cur->id))
		!= debug.skipEffects.end ()) {
		continue;
	    }

	    const auto fboProvider = std::make_shared<FBOProvider> (this);

	    // create all the fbos for this effect
	    for (const auto& fbo : cur->effect->fbos) {
		fboProvider->create (*fbo, this->m_texture->getFlags (), this->getSize ());
	    }

	    auto curEffect = cur->effect->passes.begin ();
	    auto endEffect = cur->effect->passes.end ();
	    auto curOverride = cur->passOverrides.begin ();
	    auto endOverride = cur->passOverrides.end ();

	    for (; curEffect != endEffect; ++curEffect) {
		if (!(*curEffect)->material.has_value ()) {
		    if (!(*curEffect)->command.has_value ()) {
			sLog.error ("Pass without material and command not supported");
			continue;
		    }

		    if (!(*curEffect)->source.has_value ()) {
			sLog.error ("Pass without material and source not supported");
			continue;
		    }

		    if (!(*curEffect)->target.has_value ()) {
			sLog.error ("Pass without material and target not supported");
			continue;
		    }

		    if ((*curEffect)->command != Command_Copy) {
			sLog.error ("Only copy command is supported for pass without material");
			continue;
		    }

		    auto virtualPass
			= std::make_unique<MaterialPass> (MaterialPass { .blending = BlendingMode_Normal,
									 .cullmode = CullingMode_Disable,
									 .depthtest = DepthtestMode_Disabled,
									 .depthwrite = DepthwriteMode_Disabled,
									 .shader = "commands/copy",
									 .textures = { { 0, *(*curEffect)->source } },
									 .combos = {},
									 .constants = {} });

		    const auto& config = *this->m_virtualPassess.emplace_back (std::move (virtualPass));

		    // build a pass for a copy shader
		    this->m_passes.push_back (new CPass (
			*this, fboProvider, config, std::nullopt, std::nullopt, (*curEffect)->target.value ()
		    ));
		    this->m_passOwnerEffect.push_back (cur.get ());
		} else {
		    for (auto& pass : (*curEffect)->material.value ()->passes) {
			const auto override = curOverride != endOverride
			    ? **curOverride
			    : std::optional<std::reference_wrapper<const ImageEffectPassOverride>> (std::nullopt);
			const auto target = (*curEffect)->target.has_value ()
			    ? *(*curEffect)->target
			    : std::optional<std::reference_wrapper<std::string>> (std::nullopt);

			this->m_passes.push_back (
			    new CPass (*this, fboProvider, *pass, override, (*curEffect)->binds, target)
			);
			this->m_passOwnerEffect.push_back (cur.get ());
		    }

		    if (curOverride != endOverride) {
			++curOverride;
		    }
		}
	    }
	}
    }

    if (!debug.baseOnly) {
	const auto magentaCompositeTint = findMagentaCompositeTint (this->m_image, debug.skipEffects);
	if (magentaCompositeTint.has_value ()) {
	    auto tintOverride = std::make_unique<ImageEffectPassOverride> (ImageEffectPassOverride {
		.id = -1,
		.combos = {
		    { "BLENDMODE", 30 },
		},
		.constants = {},
		.textures = {},
	    });
	    tintOverride->constants.emplace ("color", UserSettingBuilder::fromValue (magentaCompositeTint.value ()));
	    tintOverride->constants.emplace ("alpha", UserSettingBuilder::fromValue (1.0f));

	    this->m_materials.compatibilityMaterials.emplace_back (
		MaterialParser::load (this->getScene ().getScene ().project, "materials/effects/tint.json")
	    );
	    this->m_materials.compatibilityOverrides.emplace_back (std::move (tintOverride));

	    this->m_passes.push_back (new CPass (
		*this, std::make_shared<FBOProvider> (this),
		**this->m_materials.compatibilityMaterials.back ()->passes.begin (),
		*this->m_materials.compatibilityOverrides.back (), std::nullopt, std::nullopt
	    ));
	    this->m_passOwnerEffect.push_back (nullptr);
	}
    }

    // extra render pass if there's any blending to be done
    if (!debug.baseOnly && this->m_image.colorBlendMode->value->getInt () > 0) {
	this->m_materials.colorBlending.material
	    = MaterialParser::load (this->getScene ().getScene ().project, "materials/util/effectpassthrough.json");
	this->m_materials.colorBlending.override = std::make_unique<ImageEffectPassOverride> (ImageEffectPassOverride {
            .id = -1,
            .combos = {
                {"BLENDMODE", this->m_image.colorBlendMode->value->getInt()},
            },
            .constants = {},
            .textures = {},
        });

	this->m_passes.push_back (new CPass (
	    *this, std::make_shared<FBOProvider> (this), **this->m_materials.colorBlending.material->passes.begin (),
	    *this->m_materials.colorBlending.override, std::nullopt, std::nullopt
	));
	this->m_passOwnerEffect.push_back (nullptr);
    }

    if (!this->m_passes.empty ()) {
	this->m_originalFirstBlendMode = this->m_passes.front ()->getBlendingMode ();
    }

    CRenderable::setup ();

    this->setupPasses ();
    this->m_initialized = true;
}

void CImage::setupPasses () {
    // Snapshot effect visibility and build active pass list
    this->m_lastEffectVisibility.clear ();
    this->m_lastEffectVisibility.reserve (this->m_image.effects.size ());
    for (const auto& eff : this->m_image.effects) {
	this->m_lastEffectVisibility.push_back (eff->visible->value->getBool ());
    }

    this->m_activePasses.clear ();
    bool anyEffectVisible = false;
    for (size_t i = 0; i < this->m_passes.size (); i++) {
	const ImageEffect* owner = (i < this->m_passOwnerEffect.size ()) ? this->m_passOwnerEffect[i] : nullptr;
	if (owner != nullptr) {
	    if (!owner->visible->value->getBool ()) {
		continue;
	    }
	    anyEffectVisible = true;
	}
	this->m_activePasses.push_back (this->m_passes[i]);
    }

    if (this->m_image.model->passthrough && !anyEffectVisible) {
	this->m_activePasses.clear ();
	return;
    }

    if (this->m_activePasses.empty ()) {
	return;
    }

    // Lazily allocate ping-pong FBOs if multiple passes or non-final output are active
    if (this->m_activePasses.size () > 1 || !this->shouldRenderFinalPass (true)) {
	this->ensurePingPongFBOs ();
    }

    // Move blending mode to the final active pass
    if (this->m_activePasses.size () > 1) {
	this->m_activePasses.back ()->setBlendingMode (this->m_originalFirstBlendMode);
	this->m_activePasses.front ()->setBlendingMode (BlendingMode_Normal);
    } else {
	this->m_activePasses.front ()->setBlendingMode (this->m_originalFirstBlendMode);
    }

    // Reset FBO ping-pong state before wiring
    this->m_currentMainFBO = this->m_mainFBO;
    this->m_currentSubFBO = this->m_subFBO;

    std::shared_ptr<const CFBO> drawTo = this->m_currentMainFBO;
    std::shared_ptr<const TextureProvider> asInput = this->getTexture ();
    GLuint texcoord = this->getTexCoordCopy ();

    auto cur = this->m_activePasses.begin ();
    auto end = this->m_activePasses.end ();
    bool first = true;
    bool inTargetEffectSequence = false;
    std::shared_ptr<const TextureProvider> effectInput = nullptr;

    for (; cur != end; ++cur) {
	Effects::CPass* pass = *cur;
	std::shared_ptr<const CFBO> prevDrawTo = drawTo;
	bool writesToTarget = false;
	const bool isFirstPass = first;
	GLuint spacePosition = (isFirstPass)
	    ? (this->m_hasPuppetMesh ? this->m_puppetSpacePosition : this->getCopySpacePosition ())
	    : this->getPassSpacePosition ();
	const glm::mat4* projection
	    = (isFirstPass) ? &this->m_modelViewProjectionCopy : &this->m_modelViewProjectionPass;
	const glm::mat4* inverseProjection
	    = (isFirstPass) ? &this->m_modelViewProjectionCopyInverse : &this->m_modelViewProjectionPassInverse;
	first = false;

	if (isFirstPass && this->m_hasPuppetMesh) {
	    pass->setBlendingMode (BlendingMode_Translucent);
	    this->setupPuppetGeometryCallback (pass);
	}

	pass->setModelMatrix (&this->m_modelMatrix);
	pass->setViewProjectionMatrix (&this->m_viewProjectionMatrix);

	writesToTarget = this->configurePassTarget (pass, drawTo, asInput, effectInput, inTargetEffectSequence);
	if (!writesToTarget && this->shouldRenderFinalPass (std::next (cur) == end)) {
	    spacePosition = this->getSceneSpacePosition ();
	    drawTo = this->getScene ().getFBO ();
	    projection = &this->m_modelViewProjectionScreen;
	    inverseProjection = &this->m_modelViewProjectionScreenInverse;
	}

	pass->setDestination (drawTo);
	pass->setInput (asInput);
	pass->setPreviousInput (inTargetEffectSequence ? effectInput : nullptr);
	pass->setPosition (spacePosition);
	pass->setTexCoord (texcoord);
	pass->setModelViewProjectionMatrix (projection);
	pass->setModelViewProjectionMatrixInverse (inverseProjection);

	texcoord = this->getTexCoordPass ();

	if (writesToTarget) {
	    asInput = drawTo;
	    drawTo = prevDrawTo;
	} else {
	    drawTo = prevDrawTo;
	    this->pinpongFramebuffer (&drawTo, &asInput);
	    inTargetEffectSequence = false;
	    effectInput = nullptr;
	}
    }
}

void CImage::ensurePingPongFBOs () {
    if (this->m_mainFBO != nullptr && this->m_subFBO != nullptr) {
	return;
    }

    std::ostringstream nameA, nameB;
    nameA << "_rt_imageLayerComposite_" << this->getImage ().id << "_a";
    nameB << "_rt_imageLayerComposite_" << this->getImage ().id << "_b";

    const uint32_t flags = this->m_texture ? this->m_texture->getFlags () : TextureFlags_NoFlags;
    this->m_currentMainFBO = this->m_mainFBO = this->getScene ().create (
	nameA.str (), TextureFormat_ARGB8888, flags, 1, { this->m_size.x, this->m_size.y },
	{ this->m_size.x, this->m_size.y }
    );
    this->m_currentSubFBO = this->m_subFBO = this->getScene ().create (
	nameB.str (), TextureFormat_ARGB8888, flags, 1, { this->m_size.x, this->m_size.y },
	{ this->m_size.x, this->m_size.y }
    );
}

bool CImage::shouldRenderFinalPass (bool isLastPass) const {
    if (!isLastPass) {
	return false;
    }

    const auto& debug = this->getScene ().getContext ().getApp ().getContext ().settings.render.debug;
    return !(debug.noSolidFinal && this->getImage ().model->solidlayer);
}

bool CImage::configurePassTarget (
    Effects::CPass* pass, std::shared_ptr<const CFBO>& drawTo, const std::shared_ptr<const TextureProvider>& asInput,
    std::shared_ptr<const TextureProvider>& effectInput, bool& inTargetEffectSequence
) {
    if (!pass->getTarget ().has_value ()) {
	return false;
    }

    const std::string target = pass->getTarget ().value ();
    std::shared_ptr<const CFBO> resolved = pass->getFBOProvider ()->find (target);
    if (resolved == nullptr) {
	resolved = this->getScene ().findFBO (target);
    }
    if (resolved == nullptr) {
	sLog.error (
	    "Pass target FBO '", target, "' could not be resolved for object ", pass->getRenderable ().getId (),
	    " shader=", pass->getPass ().shader
	);
	return false;
    }

    if (!inTargetEffectSequence) {
	effectInput = asInput;
	inTargetEffectSequence = true;
    }
    drawTo = resolved;
    return true;
}

void CImage::pinpongFramebuffer (std::shared_ptr<const CFBO>* drawTo, std::shared_ptr<const TextureProvider>* asInput) {
    // temporarily store FBOs used
    std::shared_ptr<const CFBO> currentMainFBO = this->m_currentMainFBO;
    std::shared_ptr<const CFBO> currentSubFBO = this->m_currentSubFBO;

    if (drawTo != nullptr) {
	*drawTo = currentSubFBO;
    }
    if (asInput != nullptr) {
	*asInput = currentMainFBO;
    }

    // swap the FBOs
    this->m_currentMainFBO = currentSubFBO;
    this->m_currentSubFBO = currentMainFBO;
}

void CImage::render () {
    // do not try to render something that did not initialize successfully
    if (!this->m_initialized) {
	return;
    }

    if (!this->getImage ().visible->value->getBool ()) {
	return;
    }

    if (this->getImage ().alpha->value->getFloat () <= 0.0001f) {
	return;
    }

    // Re-wire active passes if any effect visibility changed at runtime via scripts
    if (this->m_lastEffectVisibility.size () == this->m_image.effects.size ()) {
	bool visChanged = false;
	for (size_t i = 0; i < this->m_image.effects.size (); i++) {
	    if (this->m_lastEffectVisibility[i] != this->m_image.effects[i]->visible->value->getBool ()) {
		visChanged = true;
		break;
	    }
	}
	if (visChanged) {
	    this->setupPasses ();
	}
    }

    if (this->m_activePasses.empty ()) {
	return;
    }

    glColorMask (true, true, true, true);

    // Always update screen transform (handles rotation + parallax dynamically)
    this->updateScreenSpacePosition ();

    // Update puppet skeletal animation & CPU skinning
    if (this->m_hasPuppetMesh && !this->m_puppetBones.empty ()) {
	const float now = this->getScene ().getTime ();
	float dt = (this->m_lastPuppetTime >= 0.0f) ? std::clamp (now - this->m_lastPuppetTime, 0.0f, 0.1f) : 0.0f;
	this->m_lastPuppetTime = now;
	this->updatePuppetAnimation (dt);
    }

#if !NDEBUG
    std::string str = "Image ";

    if (this->getScene ().getScene ().camera.bloom.enabled->value->getBool () && this->getId () == -1) {
	str += "bloom";
    } else {
	str += this->getImage ().name + " (" + std::to_string (this->getId ()) + ", "
	    + this->getImage ().model->material->filename + ")";
    }

    glPushDebugGroup (GL_DEBUG_SOURCE_APPLICATION, 0, -1, str.c_str ());
#endif /* DEBUG */

    auto cur = this->m_activePasses.begin ();

    for (const auto end = this->m_activePasses.end (); cur != end; ++cur) {
	if (std::next (cur) == end) {
	    glColorMask (true, true, true, false);
	}

	(*cur)->render ();
    }

    glColorMask (true, true, true, true);

#if !NDEBUG
    glPopDebugGroup ();
#endif /* DEBUG */
}

const float& CImage::getBrightness () const { return this->m_image.brightness->value->getFloat (); }

const float& CImage::getUserAlpha () const { return this->m_image.alpha->value->getFloat (); }

const float& CImage::getAlpha () const { return this->m_image.alpha->value->getFloat (); }

const glm::vec3& CImage::getColor () const { return this->m_image.color->value->getVec3 (); }

const glm::vec4& CImage::getColor4 () const { return this->m_image.color->value->getVec4 (); }

const glm::vec3& CImage::getCompositeColor () const { return this->m_image.color->value->getVec3 (); }

glm::vec2 CImage::resolveGeometrySize (float sceneWidth, float sceneHeight, glm::vec3& origin) const {
    glm::vec2 size = this->getSize ();

    if ((size.x == 0.0f || size.y == 0.0f) && this->m_texture != nullptr) {
	size.x = static_cast<float> (this->m_texture->getRealWidth ());
	size.y = static_cast<float> (this->m_texture->getRealHeight ());
    } else if (
	(size.x == 0.0f || size.y == 0.0f) && this->getImage ().model->width.has_value ()
	&& this->getImage ().model->height.has_value ()
    ) {
	size.x = static_cast<float> (this->getImage ().model->width.value ());
	size.y = static_cast<float> (this->getImage ().model->height.value ());
    }

    if (this->getImage ().model->fullscreen) {
	size = { sceneWidth, sceneHeight };
	origin = { sceneWidth / 2.0f, sceneHeight / 2.0f, 0.0f };
    }

    return size;
}

void CImage::updateScenePosition (
    const glm::vec3& origin, const glm::vec2& size, const glm::vec3& scale, float sceneWidth, float sceneHeight
) {
    const glm::vec2 scaledSize = size * glm::vec2 (scale);
    this->m_pos.x = origin.x - (scaledSize.x / 2.0f);
    this->m_pos.w = origin.y + (scaledSize.y / 2.0f);
    this->m_pos.z = origin.x + (scaledSize.x / 2.0f);
    this->m_pos.y = origin.y - (scaledSize.y / 2.0f);

    if (this->getImage ().alignment.find ("top") != std::string::npos) {
	this->m_pos.y -= scaledSize.y / 2.0f;
	this->m_pos.w -= scaledSize.y / 2.0f;
    } else if (this->getImage ().alignment.find ("bottom") != std::string::npos) {
	this->m_pos.y += scaledSize.y / 2.0f;
	this->m_pos.w += scaledSize.y / 2.0f;
    }

    if (this->getImage ().alignment.find ("left") != std::string::npos) {
	this->m_pos.x += scaledSize.x / 2.0f;
	this->m_pos.z += scaledSize.x / 2.0f;
    } else if (this->getImage ().alignment.find ("right") != std::string::npos) {
	this->m_pos.x -= scaledSize.x / 2.0f;
	this->m_pos.z -= scaledSize.x / 2.0f;
    }

    const bool useOrthoCoords = this->getScene ().getCamera ().isOrthogonal () || this->getImage ().model->fullscreen;
    if (useOrthoCoords) {
	this->m_pos.x -= sceneWidth / 2.0f;
	this->m_pos.y = sceneHeight / 2.0f - this->m_pos.y;
	this->m_pos.z -= sceneWidth / 2.0f;
	this->m_pos.w = sceneHeight / 2.0f - this->m_pos.w;
	this->m_sceneZ = 0.0f;
    } else {
	this->m_sceneZ = origin.z;
    }
}

void CImage::uploadGeometryBuffers (const glm::vec2& size) {
    GLfloat sceneSpacePosition[] = { this->m_pos.x, this->m_pos.y, this->m_sceneZ, this->m_pos.x, this->m_pos.w,
				     this->m_sceneZ, this->m_pos.z, this->m_pos.y, this->m_sceneZ, this->m_pos.z,
				     this->m_pos.y, this->m_sceneZ, this->m_pos.x, this->m_pos.w, this->m_sceneZ,
				     this->m_pos.z, this->m_pos.w, this->m_sceneZ };

    float width = 1.0f;
    float height = 1.0f;
    if (this->getTexture () != nullptr && !this->getTexture ()->isAnimated ()
	&& (this->getTexture ()->getTextureWidth (0) != this->getTexture ()->getRealWidth ()
	    || this->getTexture ()->getTextureHeight (0) != this->getTexture ()->getRealHeight ())) {
	width = static_cast<float> (this->getTexture ()->getRealWidth ())
	    / static_cast<float> (this->getTexture ()->getTextureWidth (0));
	height = static_cast<float> (this->getTexture ()->getRealHeight ())
	    / static_cast<float> (this->getTexture ()->getTextureHeight (0));
    }

    float x = 0.0f;
    float y = 0.0f;
    GLfloat realWidth = size.x;
    GLfloat realHeight = size.y;
    GLfloat realX = 0.0f;
    GLfloat realY = 0.0f;

    if (this->getImage ().model->passthrough) {
	width = 1.0f;
	height = 1.0f;
	realX = this->m_pos.x;
	realY = this->m_pos.w;
	realWidth = this->m_pos.z;
	realHeight = this->m_pos.y;

	if (this->getImage ().model->fullscreen) {
	    realX = -1.0f;
	    realY = -1.0f;
	    realWidth = 1.0f;
	    realHeight = 1.0f;
	}
    }

    GLfloat texcoordCopy[] = { x, height, x, y, width, height, width, height, x, y, width, y };
    GLfloat copySpacePosition[] = { realX,     realHeight, 0.0f, realX, realY, 0.0f, realWidth, realHeight, 0.0f,
				    realWidth, realHeight, 0.0f, realX, realY, 0.0f, realWidth, realY,      0.0f };

    glBindBuffer (GL_ARRAY_BUFFER, this->m_sceneSpacePosition);
    glBufferData (GL_ARRAY_BUFFER, sizeof (sceneSpacePosition), sceneSpacePosition, GL_DYNAMIC_DRAW);
    glBindBuffer (GL_ARRAY_BUFFER, this->m_copySpacePosition);
    glBufferData (GL_ARRAY_BUFFER, sizeof (copySpacePosition), copySpacePosition, GL_DYNAMIC_DRAW);
    glBindBuffer (GL_ARRAY_BUFFER, this->m_texcoordCopy);
    glBufferData (GL_ARRAY_BUFFER, sizeof (texcoordCopy), texcoordCopy, GL_DYNAMIC_DRAW);

    this->m_sceneCenter
	= glm::vec3 ((this->m_pos.x + this->m_pos.z) / 2.0f, (this->m_pos.y + this->m_pos.w) / 2.0f, this->m_sceneZ);
    this->m_modelViewProjectionCopy = this->getImage ().model->passthrough
	? this->m_modelViewProjectionScreen
	: glm::ortho<float> (0.0, size.x, 0.0, size.y);
    this->m_modelViewProjectionCopyInverse = glm::inverse (this->m_modelViewProjectionCopy);
    this->m_modelMatrix = glm::ortho<float> (0.0, size.x, 0.0, size.y);
}

CImage::ResolvedTransform CImage::updateGeometryBuffers () {
    auto sceneWidth = static_cast<float> (this->getScene ().getWidth ());
    auto sceneHeight = static_cast<float> (this->getScene ().getHeight ());
    const auto transform = this->resolveTransform (this->getImage ());
    glm::vec3 origin = transform.origin;
    const glm::vec3 scale = transform.scale;
    const glm::vec2 size = this->resolveGeometrySize (sceneWidth, sceneHeight, origin);
    const glm::vec2 previousSize = this->m_size;
    this->m_size = size;
    if (this->m_hasPuppetMesh && size != previousSize) {
	this->updatePuppetPositionBuffer (size);
    }

    this->updateScenePosition (origin, size, scale, sceneWidth, sceneHeight);
    this->uploadGeometryBuffers (size);
    return transform;
}

void CImage::updateScreenSpacePosition () {
    const ResolvedTransform transform = this->updateGeometryBuffers ();

    // Build rotation from angles (already in radians from scene.json — see CParticle.cpp:2119)
    const bool isOrtho = this->getScene ().getCamera ().isOrthogonal ();
    const float angle = transform.angle;
    glm::mat4 rotModel = glm::mat4 (1.0f);
    if (angle != 0.0f) {
	rotModel = glm::translate (rotModel, this->m_sceneCenter);
	rotModel = glm::rotate (rotModel, isOrtho ? -angle : angle, glm::vec3 (0.0f, 0.0f, 1.0f));
	rotModel = glm::translate (rotModel, -this->m_sceneCenter);
    }

    glm::mat4 mvp;
    if (this->getImage ().model->fullscreen && !isOrtho) {
	const float sceneW = static_cast<float> (this->getScene ().getWidth ());
	const float sceneH = static_cast<float> (this->getScene ().getHeight ());
	mvp = glm::ortho<float> (-sceneW / 2.0f, sceneW / 2.0f, -sceneH / 2.0f, sceneH / 2.0f) * rotModel;
    } else {
	mvp = this->getScene ().getCamera ().getProjection () * this->getScene ().getCamera ().getLookAt () * rotModel;
    }

    // Apply parallax displacement if enabled and this layer has non-zero parallax depth
    if (this->getScene ().getScene ().camera.parallax.enabled->value->getBool ()
	&& !this->getScene ().getContext ().getApp ().getContext ().settings.mouse.disableparallax) {
	const glm::vec2 depth = this->getImage ().parallaxDepth->value->getVec2 ();
	if (depth.x != 0.0f || depth.y != 0.0f) {
	    const glm::vec2* displacement = this->getScene ().getParallaxDisplacement ();
	    const float sceneW = static_cast<float> (this->getScene ().getWidth ());
	    const float sceneH = static_cast<float> (this->getScene ().getHeight ());
	    const float x = depth.x * displacement->x * sceneW;
	    const float y = depth.y * displacement->y * sceneH;
	    mvp = glm::translate (mvp, { x, y, 0.0f });
	}
    }

    this->m_modelViewProjectionScreen = mvp;
    this->m_modelViewProjectionScreenInverse = glm::inverse (mvp);
    if (this->getImage ().model->passthrough) {
	this->m_modelViewProjectionCopy = this->m_modelViewProjectionScreen;
	this->m_modelViewProjectionCopyInverse = this->m_modelViewProjectionScreenInverse;
    }
}

const Image& CImage::getImage () const { return this->m_image; }

glm::vec2 CImage::getSize () const {
    if (this->m_size.x > 0.0f && this->m_size.y > 0.0f) {
	return this->m_size;
    }
    if (this->m_texture == nullptr) {
	return this->getImage ().size;
    }

    return { this->m_texture->getRealWidth (), this->m_texture->getRealHeight () };
}

GLuint CImage::getSceneSpacePosition () const { return this->m_sceneSpacePosition; }

GLuint CImage::getCopySpacePosition () const { return this->m_copySpacePosition; }

GLuint CImage::getPassSpacePosition () const { return this->m_passSpacePosition; }

GLuint CImage::getTexCoordCopy () const { return this->m_texcoordCopy; }

GLuint CImage::getTexCoordPass () const { return this->m_texcoordPass; }

bool CImage::hitTest (const glm::vec2& scenePos) const {
    if (!this->m_initialized || !this->getImage ().visible->value->getBool ()) {
	return false;
    }
    const auto transform = this->resolveTransform (this->getImage ());
    const glm::vec2 scaledSize = glm::abs (this->getSize () * glm::vec2 (transform.scale));
    if (scaledSize.x <= 0.0f || scaledSize.y <= 0.0f) {
	return false;
    }

    glm::vec2 center (transform.origin.x, transform.origin.y);
    if (this->getImage ().alignment.find ("top") != std::string::npos) {
	center.y -= scaledSize.y * 0.5f;
    } else if (this->getImage ().alignment.find ("bottom") != std::string::npos) {
	center.y += scaledSize.y * 0.5f;
    }
    if (this->getImage ().alignment.find ("left") != std::string::npos) {
	center.x += scaledSize.x * 0.5f;
    } else if (this->getImage ().alignment.find ("right") != std::string::npos) {
	center.x -= scaledSize.x * 0.5f;
    }

    glm::vec2 local = scenePos - center;
    if (transform.angle != 0.0f) {
	local = rotateVec2 (local, -transform.angle);
    }

    const glm::vec2 half = scaledSize * 0.5f;
    return std::abs (local.x) <= half.x && std::abs (local.y) <= half.y;
}

size_t CImage::getPuppetLayerCount () const { return this->m_puppetLayers.size (); }

int CImage::findPuppetLayer (const std::string& nameOrId) const {
    for (size_t i = 0; i < this->m_puppetLayers.size (); i++) {
	if (this->m_puppetLayers[i].name == nameOrId) {
	    return static_cast<int> (i);
	}
    }
    try {
	const int id = std::stoi (nameOrId);
	for (size_t i = 0; i < this->m_puppetLayers.size (); i++) {
	    if (this->m_puppetLayers[i].id == id || this->m_puppetLayers[i].animationId == id) {
		return static_cast<int> (i);
	    }
	}
	if (id >= 0 && static_cast<size_t> (id) < this->m_puppetLayers.size ()) {
	    return id;
	}
    } catch (...) { }
    return -1;
}

void CImage::playPuppetLayer (size_t index) {
    if (index >= this->m_puppetLayers.size ()) {
	return;
    }
    auto& layer = this->m_puppetLayers[index];
    layer.visible = true;
    layer.playing = true;
    if (layer.animIndex >= 0 && static_cast<size_t> (layer.animIndex) < this->m_puppetAnimations.size ()) {
	const auto& anim = this->m_puppetAnimations[static_cast<size_t> (layer.animIndex)];
	if (anim.mode == "single" && anim.numFrames > 1 && layer.frame >= static_cast<float> (anim.numFrames - 1)) {
	    layer.frame = 0.0f;
	}
    }
}

void CImage::pausePuppetLayer (size_t index) {
    if (index < this->m_puppetLayers.size ()) {
	this->m_puppetLayers[index].playing = false;
    }
}

void CImage::stopPuppetLayer (size_t index) {
    if (index < this->m_puppetLayers.size ()) {
	this->m_puppetLayers[index].playing = false;
	this->m_puppetLayers[index].frame = 0.0f;
    }
}

void CImage::setPuppetLayerFrame (size_t index, float frame) {
    if (index < this->m_puppetLayers.size ()) {
	this->m_puppetLayers[index].frame = frame;
    }
}

float CImage::getPuppetLayerFrame (size_t index) const {
    return (index < this->m_puppetLayers.size ()) ? this->m_puppetLayers[index].frame : 0.0f;
}

bool CImage::isPuppetLayerPlaying (size_t index) const {
    return (index < this->m_puppetLayers.size ()) ? this->m_puppetLayers[index].playing : false;
}

void CImage::setPuppetLayerRate (size_t index, float rate) {
    if (index < this->m_puppetLayers.size ()) {
	this->m_puppetLayers[index].rate = rate;
    }
}

float CImage::getPuppetLayerRate (size_t index) const {
    return (index < this->m_puppetLayers.size ()) ? this->m_puppetLayers[index].rate : 1.0f;
}

void CImage::setPuppetLayerBlend (size_t index, float blend) {
    if (index < this->m_puppetLayers.size ()) {
	this->m_puppetLayers[index].blend = blend;
    }
}

float CImage::getPuppetLayerBlend (size_t index) const {
    return (index < this->m_puppetLayers.size ()) ? this->m_puppetLayers[index].blend : 1.0f;
}

void CImage::setPuppetLayerVisible (size_t index, bool visible) {
    if (index < this->m_puppetLayers.size ()) {
	this->m_puppetLayers[index].visible = visible;
    }
}

bool CImage::isPuppetLayerVisible (size_t index) const {
    return (index < this->m_puppetLayers.size ()) ? this->m_puppetLayers[index].visible : false;
}
