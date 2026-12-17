#pragma once

#include "Panels/AView.h"
#include "Core/CameraController.h"

namespace NLS::Editor
{
	class AViewControllable : public AView
	{
	public:
		/**
		* Constructor
		* @param p_title
		* @param p_opened
		* @param p_windowSettings
		*/
		explicit AViewControllable(UI::PanelSpec spec);

		/**
		* Update the controllable view (Handle inputs)
		* @param p_deltaTime
		*/
		virtual void Update(float p_deltaTime) override;

		/**
		* Prepare the renderer for rendering
		*/
		virtual void InitFrame() override;

		/**
		* Reset the camera transform to its initial value
		*/
		virtual void ResetCameraTransform();

		/**
		* Returns the camera controller of the controllable view
		*/
		CameraController& GetCameraController();

		/**
		* Returns the camera used by the camera controller
		*/
		virtual NLS::Render::Camera* GetCamera();

		/**
		* Reset the grid color to its initial value
		*/
		void ResetGridColor();

		/**
		* Set the camera clear color
		*/
		void ResetClearColor();

	protected:
		/**
		* Applies the reflected editor view settings that belong to this panel:
		* camera speed, grid color and background color. Implemented by each
		* view so the Scene View and Asset View keep independent settings.
		*/
		virtual void ApplyViewSettings() = 0;

        Maths::Transform camTrans;
		Maths::Vector3 m_gridColor;
		NLS::Render::Camera m_camera;
		CameraController m_cameraController;
	};
}