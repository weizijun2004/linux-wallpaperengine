#pragma once

#include "CRenderable.h"
#include "WallpaperEngine/Render/CObject.h"
#include "WallpaperEngine/Render/Objects/Effects/CPass.h"
#include "WallpaperEngine/Render/Wallpapers/CScene.h"

#include "WallpaperEngine/Render/Shaders/Shader.h"

#include "../TextureProvider.h"
#include "WallpaperEngine/Scripting/ScriptableObject.h"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <string>
#include <vector>

using namespace WallpaperEngine;
using namespace WallpaperEngine::Render;
using namespace WallpaperEngine::Scripting;
namespace WallpaperEngine::Render::Objects::Effects {
class CMaterial;
class CPass;
} // namespace WallpaperEngine::Render::Objects::Effects

namespace WallpaperEngine::Render::Objects {
class CImage final : public CRenderable, public ScriptableObject {
    friend CObject;

public:
    CImage (Wallpapers::CScene& scene, const Image& image);
    ~CImage () override;

    void setup () override;
    void render () override;

    [[nodiscard]] const Image& getImage () const;
    [[nodiscard]] glm::vec2 getSize () const;
    [[nodiscard]] bool hitTest (const glm::vec2& scenePos) const;

    // Puppet skeletal animation layer control (accessible from SceneScript)
    [[nodiscard]] size_t getPuppetLayerCount () const;
    [[nodiscard]] int findPuppetLayer (const std::string& nameOrId) const;
    void playPuppetLayer (size_t index);
    void pausePuppetLayer (size_t index);
    void stopPuppetLayer (size_t index);
    void setPuppetLayerFrame (size_t index, float frame);
    [[nodiscard]] float getPuppetLayerFrame (size_t index) const;
    [[nodiscard]] bool isPuppetLayerPlaying (size_t index) const;
    void setPuppetLayerRate (size_t index, float rate);
    [[nodiscard]] float getPuppetLayerRate (size_t index) const;
    void setPuppetLayerBlend (size_t index, float blend);
    [[nodiscard]] float getPuppetLayerBlend (size_t index) const;
    void setPuppetLayerVisible (size_t index, bool visible);
    [[nodiscard]] bool isPuppetLayerVisible (size_t index) const;

    [[nodiscard]] GLuint getSceneSpacePosition () const;
    [[nodiscard]] GLuint getCopySpacePosition () const;
    [[nodiscard]] GLuint getPassSpacePosition () const;
    [[nodiscard]] GLuint getTexCoordCopy () const;
    [[nodiscard]] GLuint getTexCoordPass () const;

    [[nodiscard]] const float& getBrightness () const override;
    [[nodiscard]] const float& getUserAlpha () const override;
    [[nodiscard]] const float& getAlpha () const override;
    [[nodiscard]] const glm::vec3& getColor () const override;
    [[nodiscard]] const glm::vec4& getColor4 () const override;
    [[nodiscard]] const glm::vec3& getCompositeColor () const override;

    /**
     * Performs a ping-pong on the available framebuffers to be able to continue rendering things to them
     *
     * @param drawTo The framebuffer to use
     * @param asInput The last texture used as output (if needed)
     */
    void pinpongFramebuffer (std::shared_ptr<const CFBO>* drawTo, std::shared_ptr<const TextureProvider>* asInput);

protected:
    void setupPasses ();

    void updateScreenSpacePosition ();

    struct ResolvedTransform {
	glm::vec3 origin;
	glm::vec3 scale;
	float angle;
    };

    [[nodiscard]] ResolvedTransform resolveTransform (const WallpaperEngine::Data::Model::Object& object) const;

    /**
     * Computes the object's own transform (origin/scale/angle) without walking the
     * parent chain. Used as the per-node step of resolveTransform.
     */
    [[nodiscard]] static ResolvedTransform localTransform (const WallpaperEngine::Data::Model::Object& object);

private:
    struct PuppetBone {
	std::string name;
	int parent = -1;
	glm::mat4 localBind { 1.0f };
	glm::mat4 invBind { 1.0f };
    };

    struct PuppetKeyframe {
	glm::vec3 pos { 0.0f };
	glm::vec3 rot { 0.0f };
	glm::vec3 scale { 1.0f };
    };

    struct PuppetAnimation {
	int id = -1;
	std::string name;
	std::string mode = "loop";
	float fps = 30.0f;
	uint32_t numFrames = 0;
	std::vector<std::vector<PuppetKeyframe>> boneFrames; // [bone][frame]
    };

    struct PuppetLayerState {
	int id = -1;
	std::string name;
	int animationId = -1;
	int animIndex = -1;
	bool additive = false;
	bool visible = false;
	bool playing = true;
	float frame = 0.0f;
	float rate = 1.0f;
	float blend = 1.0f;
	const ImageAnimationLayer* source = nullptr;
    };

    bool loadPuppetMesh (const glm::vec2& size);
    void updatePuppetAnimation (float dt);
    void updatePuppetPositionBuffer (const glm::vec2& size, const std::vector<glm::vec3>* skinnedPositions = nullptr);
    void setupPuppetGeometryCallback (Effects::CPass* pass) const;
    ResolvedTransform updateGeometryBuffers ();
    [[nodiscard]] glm::vec2 resolveGeometrySize (float sceneWidth, float sceneHeight, glm::vec3& origin) const;
    void updateScenePosition (
	const glm::vec3& origin, const glm::vec2& size, const glm::vec3& scale, float sceneWidth, float sceneHeight
    );
    void uploadGeometryBuffers (const glm::vec2& size);
    void ensurePingPongFBOs ();
    [[nodiscard]] bool shouldRenderFinalPass (bool isLastPass) const;
    bool configurePassTarget (
	Effects::CPass* pass, std::shared_ptr<const CFBO>& drawTo,
	const std::shared_ptr<const TextureProvider>& asInput, std::shared_ptr<const TextureProvider>& effectInput,
	bool& inTargetEffectSequence
    );

    GLuint m_sceneSpacePosition;
    GLuint m_copySpacePosition;
    GLuint m_passSpacePosition;
    GLuint m_texcoordCopy;
    GLuint m_texcoordPass;
    GLuint m_puppetSpacePosition = GL_NONE;
    GLuint m_puppetTexCoord = GL_NONE;
    GLuint m_puppetIndices = GL_NONE;
    GLsizei m_puppetIndexCount = 0;
    bool m_hasPuppetMesh = false;
    std::vector<GLfloat> m_puppetRawPositions = {};
    std::vector<glm::uvec4> m_puppetBoneIndices = {};
    std::vector<glm::vec4> m_puppetBoneWeights = {};
    std::vector<PuppetBone> m_puppetBones = {};
    std::vector<PuppetAnimation> m_puppetAnimations = {};
    std::vector<PuppetLayerState> m_puppetLayers = {};
    std::vector<glm::vec3> m_puppetSkinnedPositions = {};
    float m_lastPuppetTime = -1.0f;

    glm::mat4 m_modelViewProjectionScreen = {};
    glm::mat4 m_modelViewProjectionPass = {};
    glm::mat4 m_modelViewProjectionCopy = {};
    glm::mat4 m_modelViewProjectionScreenInverse = {};
    glm::mat4 m_modelViewProjectionPassInverse = {};
    glm::mat4 m_modelViewProjectionCopyInverse = {};

    glm::mat4 m_modelMatrix = {};
    glm::mat4 m_viewProjectionMatrix = {};

    std::shared_ptr<const CFBO> m_mainFBO = nullptr;
    std::shared_ptr<const CFBO> m_subFBO = nullptr;
    std::shared_ptr<const CFBO> m_currentMainFBO = nullptr;
    std::shared_ptr<const CFBO> m_currentSubFBO = nullptr;

    const Image& m_image;

    std::vector<Effects::CPass*> m_passes = {};
    std::vector<const ImageEffect*> m_passOwnerEffect = {};
    std::vector<Effects::CPass*> m_activePasses = {};
    std::vector<bool> m_lastEffectVisibility = {};
    BlendingMode m_originalFirstBlendMode = BlendingMode_Normal;
    std::vector<MaterialPassUniquePtr> m_virtualPassess = {};

    glm::vec4 m_pos = {};
    float m_sceneZ = 0.0f;
    glm::vec3 m_sceneCenter = {};
    glm::vec2 m_size = {};

    bool m_initialized = false;

    struct {
	struct {
	    MaterialUniquePtr material;
	    ImageEffectPassOverrideUniquePtr override;
	} colorBlending;
	std::vector<MaterialUniquePtr> compatibilityMaterials = {};
	std::vector<ImageEffectPassOverrideUniquePtr> compatibilityOverrides = {};
    } m_materials;
};
} // namespace WallpaperEngine::Render::Objects
