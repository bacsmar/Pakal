///////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 The PakalEngine Open Source Project
// File: CameraComponent3D_Bgfx.h
//
// Purpose: 3D perspective camera component for bgfx
//
///////////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once
#include "Config.h"
#include "ICameraComponent_Bgfx.h"
#include <ostream>
#include <type_traits>
#include <cmath>
#include "math/vector3.h"
#include <bgfx/bgfx.h>
#include "components/CameraComponent3D.h"

namespace Pakal
{
	class BgfxGraphicsSystem;

	class _PAKALExport CameraComponent3D_Bgfx : public CameraComponent3D, public ICameraComponent_Bgfx
	{
		DECLARE_RTTI_WITH_BASE(CameraComponent3D_Bgfx, CameraComponent3D);

	public:
		explicit CameraComponent3D_Bgfx(BgfxGraphicsSystem* graphicsSystem = nullptr);
		virtual ~CameraComponent3D_Bgfx();

		void set_perspective(float fovYDegrees, float nearPlane = 0.1f, float farPlane = 2000.0f);
		// Where it draws in the frame (pixels of the render size). Until a game sets one, the camera draws over the whole
		// frame at its current size: a window resized or maximized keeps the picture filling it
		void set_viewport(int x, int y, int width, int height);
		// The rect it draws in for a frame of that render size: the one set_viewport gave, else all of it
		void viewport_for(uint32_t renderWidth, uint32_t renderHeight, int out[4]) const;

		void set_position(float x, float y, float z);
		void set_position(const tmath::vectorn<float, 3>& pos);
		tmath::vectorn<float, 3> get_position() const { return m_position; }

		void set_rotation(float yawRadians, float pitchRadians);
		float get_yaw() const { return m_yaw; }
		float get_pitch() const { return m_pitch; }

		void look_at(float x, float y, float z);
		void clear_look_at();

		void update(float deltaTime);
		void apply_camera(bgfx::ViewId viewId) override;

		const float* get_view_matrix() const { return m_view; }
		const float* get_projection_matrix() const { return m_proj; }
		bool get_focus(float& x, float& y, float& z) const override
		{
			if (!m_hasLookAt)
			{
				return false;
			}
			x = m_lookAtTarget[0];
			y = m_lookAtTarget[1];
			z = m_lookAtTarget[2];
			return true;
		}
		bool get_projection(float& scaleX, float& scaleY, float& nearPlane, float& farPlane) const override
		{
			scaleX = m_proj[0];
			scaleY = m_proj[5];
			nearPlane = m_nearPlane;
			farPlane = m_farPlane;
			return true;
		}
		bool get_view_projection(const float*& view, const float*& proj) const override
		{
			view = m_view;
			proj = m_proj;
			return true;
		}

	private:
		void update_matrices();

		float m_view[16];
		float m_proj[16];

		tmath::vectorn<float, 3> m_position;
		float m_yaw;
		float m_pitch;

		bool m_hasLookAt;
		tmath::vectorn<float, 3> m_lookAtTarget;

		float m_fovYDegrees;
		float m_nearPlane;
		float m_farPlane;
		int m_viewport[4];
		void refresh_viewport();
		bool m_viewportSet = false;   // set_viewport called: the rect stays; else it follows the frame's size
		int m_applied[4] = { 0, 0, 1280, 720 };   // the rect the matrices were made for (its aspect)

		bool m_matricesDirty;
		BgfxGraphicsSystem* m_graphics_system;
	};
}
