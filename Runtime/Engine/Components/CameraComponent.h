
#pragma once

#include "Components/Component.h"
#include "EngineDef.h"
#include "Engine/LayerMask.h"
#include "Math/Vector3.h"
#include "Math/Vector4.h"
#include "Reflection/Macros.h"
#include "Rendering/Settings/EProjectionMode.h"
#include "Components/CameraComponent.generated.h"
#include <memory>

namespace NLS::Render
{
	class Camera;
}

namespace NLS::Engine
{
	/**
	* Represents a camera entity. Its position will determine its view matrix
	*/
	CLASS(NLS_ENGINE_API CameraComponent, Scriptable, ComponentMenu("Rendering/Camera"), Tag("DisallowMultipleComponent"), Icon("editor.icon.toolbar.camera")) : public Component
	{
    public:
		GENERATED_BODY()
		/**
		* Constructor
		*/
		CameraComponent();

		/**
		* Destructor
		*/
		~CameraComponent() = default;

		void OnCreate() override;
        ENUM(ECameraClearMode) { SKYBOX = 0, SOLID_COLOR = 1, DEPTH_ONLY = 2, NOTHING = 3 };
        FUNCTION(Scriptable) int GetTargetDisplay() const { return targetDisplay; }
        FUNCTION(Scriptable) void SetTargetDisplay(int value);
        FUNCTION(Scriptable) float GetDepth() const { return depth; }
        FUNCTION(Scriptable) void SetDepth(float value);
        FUNCTION() Maths::Vector4 GetViewportRect() const { return viewportRect; }
        FUNCTION() void SetViewportRect(Maths::Vector4 value);
        FUNCTION() ECameraClearMode GetClearMode() const { return clearMode; }
        FUNCTION() void SetClearMode(ECameraClearMode value);
        ENUM(ETransparencySortMode) { CameraDepth=0, CustomAxis=1 };
        FUNCTION() ETransparencySortMode GetTransparencySortMode() const { return transparencySortMode; }
        FUNCTION() void SetTransparencySortMode(ETransparencySortMode value);
        FUNCTION(Scriptable) int GetTransparencySortModeValue() const { return int(transparencySortMode); }
        FUNCTION(Scriptable) void SetTransparencySortModeValue(int value) { SetTransparencySortMode(static_cast<ETransparencySortMode>(value)); }
        FUNCTION(Scriptable) Maths::Vector3 GetTransparencySortAxis() const { return transparencySortAxis; }
        FUNCTION(Scriptable) void SetTransparencySortAxis(Maths::Vector3 value);
		/**
		* Sets the fov of the camera to the given value
		* @param p_value
		*/
        FUNCTION(Scriptable)
        void SetFov(float p_value);

        /**
        * Sets the size of the camera to the given value
        * @param p_value
        */
        FUNCTION(Scriptable)
        void SetSize(float p_value);

		/**
		* Sets the near of the camera to the given value
		* @param p_value
		*/
        FUNCTION(Scriptable)
        void SetNear(float p_value);

		/**
		* Sets the far of the camera to the given value
		* @param p_value
		*/
        FUNCTION(Scriptable)
        void SetFar(float p_value);

		/**
		* Sets the clear color of the camera to the given value
		* @param p_value
		*/
        FUNCTION(Scriptable)
        void SetClearColor(const Maths::Vector3& p_clearColor);

		/**
		* Defines if the camera should apply frustum geometry culling in rendering
		* @param p_enable
		*/
        FUNCTION()
			 void SetFrustumGeometryCulling(bool p_enable);

		/**
		* Defines if the camera should apply frustum light culling in rendering
		* @param p_enable
		*/
        FUNCTION()
			 void SetFrustumLightCulling(bool p_enable);

        /**
        * Defines the projection mode the camera should adopt
        * @param p_projectionMode
        */
        FUNCTION(Scriptable)
        void SetProjectionMode(NLS::Render::EProjectionMode p_projectionMode);

		/**
		* Defines which object layers this camera should render.
		* @param p_visibleLayers
		*/
		 FUNCTION()
		 void SetVisibleLayers(NLS::Engine::LayerMask p_visibleLayers);

		/**
		* Returns the fov of the camera
		*/
        FUNCTION(Scriptable)
        float GetFov() const;

        /**
        * Returns the size of the camera
        */
        FUNCTION(Scriptable)
        float GetSize() const;

		/**
		* Returns the near of the camera
		*/
        FUNCTION(Scriptable)
        float GetNear() const;

		/**
		* Returns the far of the camera
		*/
        FUNCTION(Scriptable)
        float GetFar() const;

		/**
		* Returns the clear color of the camera
		*/
        FUNCTION(Scriptable)
        const Maths::Vector3& GetClearColor() const;

		/**
		* Returns true if the frustum geometry culling is enabled
		*/
        FUNCTION()
			 bool HasFrustumGeometryCulling() const;

		/**
		* Returns true if the frustum light culling is enabled
		*/
        FUNCTION()
			 bool HasFrustumLightCulling() const;

        /**
        * Returns the current projection mode
        */
        FUNCTION(Scriptable)
        NLS::Render::EProjectionMode GetProjectionMode() const;

		/**
		* Returns which object layers this camera renders.
		*/
		 FUNCTION()
		 NLS::Engine::LayerMask GetVisibleLayers() const;

		/**
		* Returns the Rendering camera instance attached to this component
		*/
        FUNCTION()
		Render::Camera* GetCamera();

        // Captured on the game thread for rendering. GetCamera retains its
        // authoring Transform and existing scripting/C++ mutation semantics.
        Render::Camera* GetRenderCamera();


		private:
                PROPERTY(DisplayName("Transparency Sort Mode"), Getter(GetTransparencySortMode), Setter(SetTransparencySortMode))
                ETransparencySortMode transparencySortMode=ETransparencySortMode::CameraDepth;
                PROPERTY(DisplayName("Transparency Sort Axis"), Getter(GetTransparencySortAxis), Setter(SetTransparencySortAxis))
                Maths::Vector3 transparencySortAxis{0,1,0};
                PROPERTY(DisplayName("Target Display"), Getter(GetTargetDisplay), Setter(SetTargetDisplay), Range(0, 7)) int targetDisplay = 0;
                PROPERTY(DisplayName("Depth"), Getter(GetDepth), Setter(SetDepth)) float depth = 0;
                PROPERTY(DisplayName("Viewport Rect"), Getter(GetViewportRect), Setter(SetViewportRect)) Maths::Vector4 viewportRect = {0,0,1,1};
                PROPERTY(DisplayName("Clear Mode"), Getter(GetClearMode), Setter(SetClearMode)) ECameraClearMode clearMode = ECameraClearMode::SKYBOX;
			PROPERTY(DisplayName("Field Of View"), Getter(GetFov), Setter(SetFov))
			float fov = 45.0f;
			PROPERTY(DisplayName("Orthographic Size"), Getter(GetSize), Setter(SetSize))
			float size = 5.0f;
			// near/far are legacy preprocessor macros on Windows, so the backing
			// members keep a distinct name and map the historical keys.
			PROPERTY(DisplayName("Near Clip"), FormerlySerializedAs("near"), Getter(GetNear), Setter(SetNear))
			float nearClip = 0.1f;
			PROPERTY(DisplayName("Far Clip"), FormerlySerializedAs("far"), Getter(GetFar), Setter(SetFar))
			float farClip = 100.0f;
            PROPERTY(DisplayName("Clear Color"), Tag("ColorUsage"), Getter(GetClearColor), Setter(SetClearColor))
            Maths::Vector3 clearColor = {0.1921569f, 0.3019608f, 0.4745098f};
			PROPERTY(DisplayName("Frustum Geometry Culling"), Getter(HasFrustumGeometryCulling), Setter(SetFrustumGeometryCulling))
			bool frustumGeometryCulling = false;
			PROPERTY(DisplayName("Frustum Light Culling"), Getter(HasFrustumLightCulling), Setter(SetFrustumLightCulling))
			bool frustumLightCulling = false;
			PROPERTY(DisplayName("Projection Mode"), Getter(GetProjectionMode), Setter(SetProjectionMode))
			NLS::Render::EProjectionMode projectionMode = NLS::Render::EProjectionMode::PERSPECTIVE;
			PROPERTY(DisplayName("Visible Layers"), Getter(GetVisibleLayers), Setter(SetVisibleLayers))
			NLS::Engine::LayerMask visibleLayers = NLS::Engine::LayerMask{0xFFFFFFFFu};
			Render::Camera* m_camera = nullptr;
                struct PresentationCamera;
                std::shared_ptr<PresentationCamera> m_presentationCamera;
	};
}
