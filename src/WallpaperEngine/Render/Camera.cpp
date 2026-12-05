#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "Camera.h"

using namespace WallpaperEngine;
using namespace WallpaperEngine::Render;

Camera::Camera (Wallpapers::CScene& scene, const SceneData::Camera& camera) :
    m_width (0), m_height (0), m_eye (camera.configuration.eye), m_center (camera.configuration.center),
    m_up (camera.configuration.up), m_camera (camera), m_scene (scene) {
    // get the lookat position
    // TODO: ENSURE THIS IS ONLY USED WHEN NOT DOING AN ORTOGRAPHIC CAMERA AS IT THROWS OFF POINTS
    this->m_lookat = glm::lookAt (this->m_eye, this->m_center, this->m_up);
}

Camera::~Camera () = default;

const glm::vec3& Camera::getCenter () const { return this->m_center; }

const glm::vec3& Camera::getEye () const { return this->m_eye; }

const glm::vec3& Camera::getUp () const { return this->m_up; }

void Camera::setCameraTransforms (const glm::vec3& eye, const glm::vec3& center, const glm::vec3& up) {
    this->m_eye = eye;
    this->m_center = center;
    this->m_up = up;
    this->m_lookat = glm::lookAt (this->m_eye, this->m_center, this->m_up);
    if (this->m_isOrthogonal && this->m_width > 0.0f && this->m_height > 0.0f) {
	const float nearz = std::min (0.0f, this->m_camera.projection.nearz->value->getFloat ());
	const float farz = std::max (1000.0f, this->m_camera.projection.farz->value->getFloat ());
	this->m_projection
	    = glm::ortho<float> (-this->m_width / 2.0f, this->m_width / 2.0f, -this->m_height / 2.0f, this->m_height / 2.0f, nearz, farz);
	this->m_projection = glm::translate (this->m_projection, this->m_eye);
    }
}

const glm::mat4& Camera::getProjection () const { return this->m_projection; }

const glm::mat4& Camera::getLookAt () const { return this->m_lookat; }

bool Camera::isOrthogonal () const { return this->m_isOrthogonal; }

Wallpapers::CScene& Camera::getScene () const { return this->m_scene; }

float Camera::getWidth () const { return this->m_width; }

float Camera::getHeight () const { return this->m_height; }

float Camera::getFov () const { return this->m_camera.projection.fov->value->getFloat (); }

float Camera::getNearZ () const { return this->m_camera.projection.nearz->value->getFloat (); }

float Camera::getFarZ () const { return this->m_camera.projection.farz->value->getFloat (); }

void Camera::setOrthogonalProjection (const float width, const float height) {
    this->m_width = width;
    this->m_height = height;

    // Orthogonal 2D scenes place layers at z = 0 with eye.z = 0; clamp nearz <= 0
    // so general.nearz (e.g. 0.01) never clips the z = 0 scene plane.
    const float nearz = std::min (0.0f, this->m_camera.projection.nearz->value->getFloat ());
    const float farz = std::max (1000.0f, this->m_camera.projection.farz->value->getFloat ());

    this->m_projection = glm::ortho<float> (-width / 2.0, width / 2.0, -height / 2.0, height / 2.0, nearz, farz);
    this->m_projection = glm::translate (this->m_projection, this->getEye ());
    this->m_isOrthogonal = true;
}

void Camera::setPerspectiveProjection (const float width, const float height) {
    this->m_width = width;
    this->m_height = height;

    const float fov = glm::clamp (this->getFov (), 1.0f, 175.0f);
    const float nearz = std::max (0.01f, this->getNearZ ());
    const float farz = std::max (nearz + 1.0f, this->getFarZ ());
    const float aspect = (height > 0.0f) ? (width / height) : (16.0f / 9.0f);

    this->m_projection = glm::perspective (glm::radians (fov), aspect, nearz, farz);
    // Scene FBO is presented Y-flipped (NDC -1 = screen top, NDC +1 = screen bottom).
    // Negating [1][1] maps world Y-up (+Y) to screen top while keeping X-right and -Z forward.
    this->m_projection[1][1] *= -1.0f;
    this->m_isOrthogonal = false;
}