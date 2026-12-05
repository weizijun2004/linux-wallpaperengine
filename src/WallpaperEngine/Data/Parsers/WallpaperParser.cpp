#include "WallpaperParser.h"

#include "ObjectParser.h"
#include "WallpaperEngine/Data/Model/Project.h"
#include "WallpaperEngine/Data/Model/Wallpaper.h"
#include "WallpaperEngine/FileSystem/Container.h"
#include "WallpaperEngine/Logging/Log.h"

#include <glm/gtc/matrix_transform.hpp>

using namespace WallpaperEngine::Data::Parsers;

WallpaperUniquePtr WallpaperParser::parse (const JSON& file, Project& project) {
    switch (project.type) {
	case Project::Type_Scene:
	    return parseScene (file, project);
	case Project::Type_Video:
	    return parseVideo (file, project);
	case Project::Type_Web:
	    return parseWeb (file, project);
	default:
	    sLog.exception ("Unexpected project type value found... This is likely a bug");
    }
}

SceneUniquePtr WallpaperParser::parseScene (const JSON& file, Project& project) {
    const auto scene = JSON::parse (project.assetLocator->readString (file));
    const auto camera = scene.require ("camera", "Scenes must have a camera section");
    const auto general = scene.require ("general", "Scenes must have a general section");
    const auto projectionOpt = general.optional ("orthogonalprojection");
    const bool isPerspective = !projectionOpt.has_value () || projectionOpt->is_null ();
    const bool isAuto = !isPerspective && projectionOpt->optional ("auto", false);
    const int projWidth
	= (isPerspective || isAuto) ? 0 : projectionOpt->require<int> ("width", "Projection must have a width");
    const int projHeight
	= (isPerspective || isAuto) ? 0 : projectionOpt->require<int> ("height", "Projection must have a height");
    const auto objects = scene.require ("objects", "Scenes must have an objects section");
    const auto& properties = project.properties;

    glm::vec3 camCenter = camera.require<glm::vec3> ("center", "Camera must have a center position");
    glm::vec3 camEye = camera.require<glm::vec3> ("eye", "Camera must have an eye position");
    glm::vec3 camUp = camera.require<glm::vec3> ("up", "Camera must have an up position");
    auto fovSetting = general.optional ("fov").has_value () ? general.user ("fov", properties, 50.0f)
							    : camera.user ("fov", properties, 50.0f);

    // 3D perspective scenes define a default scene camera object ("camera": "default") whose
    // origin/angles/fov frame the actual wallpaper (scene.camera is the editor viewport camera).
    if (isPerspective) {
	for (const auto& obj : objects) {
	    const auto camTag = obj.optional<std::string> ("camera");
	    if (!camTag.has_value () || (*camTag != "default" && !camTag->empty ())) {
		continue;
	    }
	    const auto objEye = obj.optional<glm::vec3> ("origin");
	    if (objEye.has_value ()) {
		camEye = *objEye;
		glm::mat4 rot (1.0f);
		if (const auto ang = obj.optional<glm::vec3> ("angles"); ang.has_value ()) {
		    rot = glm::rotate (rot, ang->z, glm::vec3 (0.0f, 0.0f, 1.0f));
		    rot = glm::rotate (rot, ang->y, glm::vec3 (0.0f, 1.0f, 0.0f));
		    rot = glm::rotate (rot, ang->x, glm::vec3 (1.0f, 0.0f, 0.0f));
		}
		const glm::vec3 forward = glm::vec3 (rot * glm::vec4 (0.0f, 0.0f, -1.0f, 0.0f));
		camCenter = camEye + forward;
		camUp = glm::vec3 (rot * glm::vec4 (0.0f, 1.0f, 0.0f, 0.0f));
	    }
	    if (obj.optional ("fov").has_value ()) {
		const float zoom = std::max (0.01f, obj.optional<float> ("zoom", 1.0f));
		auto objFov = obj.user ("fov", properties, 50.0f);
		if (zoom != 1.0f && objFov && objFov->value) {
		    objFov->value->update (
			objFov->value->getFloat () / zoom, DynamicValue::UpdateSource::Initialization
		    );
		}
		fovSetting = std::move (objFov);
	    }
	    break;
	}
    }

    auto nearzSetting = general.optional ("nearz").has_value () ? general.user ("nearz", properties, 0.1f)
								: camera.user ("nearz", properties, 0.0f);
    auto farzSetting = general.optional ("farz").has_value () ? general.user ("farz", properties, 10000.0f)
							      : camera.user ("farz", properties, 1000.0f);

    return std::make_unique <Scene> (
        WallpaperData {
            .filename = "",
            .project = project
        }, SceneData {
            .colors = {
                .ambient  = general.user ("ambientcolor", properties, glm::vec3 (0.0f)),
                .skylight = general.user ("skylightcolor", properties, glm::vec3 (0.0f)),
                .clear = general.user ("clearcolor", properties, glm::vec3 (1.0f)),
            },
            .camera = {
                .fade = general.user ("camerafade", properties, false),
                .preview = general.optional ("camerapreview", false),
                .bloom = {
                    .enabled = general.user ("bloom", properties, false),
                    .strength = general.user ("bloomstrength", properties, 0.0f),
                    .threshold = general.user ("bloomthreshold", properties, 0.0f),
                },
                .parallax = {
                    .enabled = general.user ("cameraparallax", properties, false),
                    .amount = general.user ("cameraparallaxamount", properties, 1.0f),
                    .delay = general.user ("cameraparallaxdelay", properties, 0.0f),
                    .mouseInfluence = general.user ("cameraparallaxmouseinfluence", properties, 1.0f),
                },
                .shake = {
                    .enabled = general.user ("camerashake", properties, false),
                    .amplitude = general.user ("camerashakeamplitude", properties, 0.0f),
                    .roughness = general.user ("camerashakeroughness", properties, 0.0f),
                    .speed = general.user ("camerashakespeed", properties, 0.0f),
                },
                .configuration = {
                    .center = camCenter,
                    .eye = camEye,
                    .up = camUp,
                },
                .projection = {
                    .width  = projWidth,
                    .height = projHeight,
                    .isAuto = isAuto,
                    .isPerspective = isPerspective,
                    .nearz = std::move (nearzSetting),
                    .farz = std::move (farzSetting),
                    .fov = std::move (fovSetting)
                }
            },
            .objects = parseObjects (objects, project),
        }
    );
}

VideoUniquePtr WallpaperParser::parseVideo (const JSON& file, Project& project) {
    return std::make_unique<Video> (WallpaperData { .filename = file, .project = project });
}

WebUniquePtr WallpaperParser::parseWeb (const JSON& file, Project& project) {
    return std::make_unique<Web> (WallpaperData {
	.filename = file,
	.project = project,
    });
}

ObjectList WallpaperParser::parseObjects (const JSON& objects, const Project& project) {
    ObjectList result = {};

    for (const auto& cur : objects) {
	result.emplace_back (ObjectParser::parse (cur, project));
    }

    return result;
}