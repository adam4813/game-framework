#ifdef ENGINE_DEBUG_UI

#include "raylib_imgui.hpp"

#include <imgui.h>
#include <raylib.h>
#include <rlgl.h>

namespace engine::render {

namespace {

// Puts rlgl in the state ImGui geometry expects — screen-space ortho projection, no depth test,
// straight alpha blending — independent of what the scene left behind. Matrices are pushed so
// Draw can restore them.
void SetupRenderState(const ImDrawData& draw_data) {
	rlDrawRenderBatchActive();
	rlDisableDepthTest();
	rlDisableBackfaceCulling();
	rlSetBlendMode(RL_BLEND_ALPHA);

	rlMatrixMode(RL_PROJECTION);
	rlPushMatrix();
	rlLoadIdentity();
	const ImVec2 min = draw_data.DisplayPos;
	const ImVec2 max{min.x + draw_data.DisplaySize.x, min.y + draw_data.DisplaySize.y};
	rlOrtho(min.x, max.x, max.y, min.y, -1.0, 1.0);
	rlMatrixMode(RL_MODELVIEW);
	rlPushMatrix();
	rlLoadIdentity();
}

// Restores the matrices SetupRenderState pushed. rlgl has one stack shared by both matrix modes, so
// pop in reverse push order: modelview, then projection.
void PopRenderState() {
	rlMatrixMode(RL_MODELVIEW);
	rlPopMatrix();
	rlMatrixMode(RL_PROJECTION);
	rlPopMatrix();
	rlMatrixMode(RL_MODELVIEW);
}

// Uploads `texture`'s pixels as a new GPU texture and returns its id.
unsigned int Upload(const ImTextureData& texture) {
	// Image only borrows the pixels for the upload; ImGui keeps ownership.
	const Image image{
		.data = texture.Pixels,
		.width = texture.Width,
		.height = texture.Height,
		.mipmaps = 1,
		.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, // ImGui's default, which the debug UI leaves alone
	};
	const Texture2D uploaded = LoadTextureFromImage(image);
	SetTextureFilter(uploaded, TEXTURE_FILTER_BILINEAR);
	return uploaded.id;
}

} // namespace

RaylibImGui::~RaylibImGui() {
	for (const unsigned int id : textures_) {
		rlUnloadTexture(id);
	}
}

void RaylibImGui::SyncTextures(const ImDrawData& draw_data) {
	if (draw_data.Textures == nullptr) {
		return;
	}
	for (ImTextureData* texture : *draw_data.Textures) {
		const auto id = static_cast<unsigned int>(texture->TexID);
		switch (texture->Status) {
		case ImTextureStatus_WantCreate:
		{
			const unsigned int uploaded = Upload(*texture);
			textures_.insert(uploaded);
			texture->SetTexID(static_cast<ImTextureID>(uploaded));
			texture->SetStatus(ImTextureStatus_OK);
			break;
		}
		case ImTextureStatus_WantUpdates:
			// The whole texture: ImGui asks only when a panel first shows a new glyph.
			rlUpdateTexture(
				id,
				0,
				0,
				texture->Width,
				texture->Height,
				RL_PIXELFORMAT_UNCOMPRESSED_R8G8B8A8,
				texture->Pixels
			);
			texture->SetStatus(ImTextureStatus_OK);
			break;
		case ImTextureStatus_WantDestroy:
			if (texture->UnusedFrames > 0) { // 0: this Frame still draws with it
				rlUnloadTexture(id);
				textures_.erase(id);
				texture->SetTexID(ImTextureID_Invalid);
				texture->SetStatus(ImTextureStatus_Destroyed);
			}
			break;
		case ImTextureStatus_OK:
		case ImTextureStatus_Destroyed: break;
		}
	}
}

void RaylibImGui::Draw(const ImDrawData* draw_data) {
	if (!draw_data) {
		return;
	}

	SyncTextures(*draw_data);
	SetupRenderState(*draw_data);
	rlEnableScissorTest();

	const float display_height = draw_data->DisplaySize.y;
	for (const ImDrawList* cmd_list : draw_data->CmdLists) {
		for (const ImDrawCmd& cmd : cmd_list->CmdBuffer) {
			// Clip rect → GL scissor (origin bottom-left).
			const float clip_x = cmd.ClipRect.x - draw_data->DisplayPos.x;
			const float clip_y = cmd.ClipRect.y - draw_data->DisplayPos.y;
			const float clip_w = cmd.ClipRect.z - cmd.ClipRect.x;
			const float clip_h = cmd.ClipRect.w - cmd.ClipRect.y;
			if (clip_w <= 0.0f || clip_h <= 0.0f) {
				continue; // fully clipped; GL rejects a negative scissor and would keep the last one
			}
			rlScissor(
				static_cast<int>(clip_x),
				static_cast<int>(display_height - (clip_y + clip_h)),
				static_cast<int>(clip_w),
				static_cast<int>(clip_h)
			);

			if (cmd.UserCallback == ImDrawCallback_ResetRenderState) {
				// A sentinel, not a function: re-apply our state (pop first to keep the stack balanced).
				rlDrawRenderBatchActive();
				PopRenderState();
				SetupRenderState(*draw_data);
				continue;
			}
			if (cmd.UserCallback) {
				cmd.UserCallback(cmd_list, &cmd);
				continue;
			}

			// Texture after rlBegin: a mode change in rlBegin opens a new draw call bound to the
			// default (white) texture, which would discard an earlier rlSetTexture.
			rlBegin(RL_TRIANGLES);
			rlSetTexture(static_cast<unsigned int>(cmd.GetTexID()));
			for (unsigned int i = 0; i < cmd.ElemCount; ++i) {
				const ImDrawIdx idx = cmd_list->IdxBuffer[static_cast<int>(cmd.IdxOffset + i)];
				const ImDrawVert& v = cmd_list->VtxBuffer[static_cast<int>(cmd.VtxOffset + idx)];
				rlColor4ub(
					static_cast<unsigned char>(v.col >> IM_COL32_R_SHIFT),
					static_cast<unsigned char>(v.col >> IM_COL32_G_SHIFT),
					static_cast<unsigned char>(v.col >> IM_COL32_B_SHIFT),
					static_cast<unsigned char>(v.col >> IM_COL32_A_SHIFT)
				);
				rlTexCoord2f(v.uv.x, v.uv.y);
				rlVertex2f(v.pos.x, v.pos.y);
			}
			rlEnd();
			rlDrawRenderBatchActive();
		}
	}

	rlSetTexture(0);
	rlDisableScissorTest();
	rlEnableBackfaceCulling();
	PopRenderState();
}

} // namespace engine::render

#endif // ENGINE_DEBUG_UI
