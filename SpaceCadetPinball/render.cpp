#include "pch.h"
#include "render.h"

#include "GroupData.h"
#include "memory.h"
#include "options.h"
#include "pb.h"
#include "TPinballTable.h"
#include "winmain.h"

int render::many_dirty, render::many_sprites, render::many_balls;
render_sprite_type_struct **render::dirty_list, **render::sprite_list, **render::ball_list;
zmap_header_type* render::background_zmap;
int render::zmap_offset, render::zmap_offsetY, render::offset_x, render::offset_y;
float render::zscaler, render::zmin, render::zmax;
rectangle_type render::vscreen_rect;
gdrv_bitmap8 render::vscreen, *render::background_bitmap, render::ball_bitmap[20];
zmap_header_type render::zscreen;
SDL_Texture* render::vScreenTex = nullptr;
SDL_Rect render::DestinationRect{};
rectangle_type render::vscreen_dirty_rects[render::MaxVScreenDirtyRects]{};
int render::vscreen_dirty_count = 0;
bool render::vscreen_full_dirty = false;
bool render::balls_dirty = false;

void render::init(gdrv_bitmap8* bmp, float zMin, float zScaler, int width, int height)
{
	++memory::critical_allocation;
	zscaler = zScaler;
	zmin = zMin;
	zmax = 4294967300.0f / zScaler + zMin;
	sprite_list = memory::allocate<render_sprite_type_struct*>(1000);
	dirty_list = memory::allocate<render_sprite_type_struct*>(1000);
	ball_list = memory::allocate<render_sprite_type_struct*>(20);
	gdrv::create_bitmap(&vscreen, width, height, width, false);
	zdrv::create_zmap(&zscreen, width, height);
	zdrv::fill(&zscreen, zscreen.Width, zscreen.Height, 0, 0, 0xFFFF);
	vscreen_rect.YPosition = 0;
	vscreen_rect.XPosition = 0;
	vscreen_rect.Width = width;
	vscreen_rect.Height = height;
	vscreen.YPosition = 0;
	vscreen.XPosition = 0;
	for (auto& ballBmp : ball_bitmap)
		gdrv::create_bitmap(&ballBmp, 64, 64, 64, false);

	background_bitmap = bmp;
	if (bmp)
		gdrv::copy_bitmap(&vscreen, width, height, 0, 0, bmp, 0, 0);
	else
		gdrv::fill_bitmap(&vscreen, vscreen.Width, vscreen.Height, 0, 0, 0);

	{
		UsingSdlHint hint{SDL_HINT_RENDER_SCALE_QUALITY, options::Options.LinearFiltering ? "linear" : "nearest"};
		vScreenTex = SDL_CreateTexture
		(
			winmain::Renderer,
			SDL_PIXELFORMAT_ARGB8888,
			SDL_TEXTUREACCESS_STATIC,
			width, height
		);
		SDL_SetTextureBlendMode(vScreenTex, SDL_BLENDMODE_NONE);
	}
	vscreen_dirty_count = 0;
	vscreen_full_dirty = true;
	balls_dirty = false;
	--memory::critical_allocation;
}

void render::uninit()
{
	gdrv::destroy_bitmap(&vscreen);
	zdrv::destroy_zmap(&zscreen);
	for (auto i = many_sprites - 1; i >= 0; --i)
		remove_sprite(sprite_list[i]);
	for (auto j = many_balls - 1; j >= 0; --j)
		remove_ball(ball_list[j]);
	for (auto& ballBmp : ball_bitmap)
		gdrv::destroy_bitmap(&ballBmp);
	memory::free(ball_list);
	memory::free(dirty_list);
	memory::free(sprite_list);
	many_sprites = 0;
	many_dirty = 0;
	many_balls = 0;
	vscreen_dirty_count = 0;
	vscreen_full_dirty = false;
	balls_dirty = false;
	SDL_DestroyTexture(vScreenTex);
}

void render::vscreen_modified(int x, int y, int width, int height)
{
	if (width <= 0 || height <= 0 || vscreen_full_dirty)
		return;

	rectangle_type rect{x, y, width, height};
	rectangle_type clipped{};
	if (!maths::rectangle_clip(&rect, &vscreen_rect, &clipped))
		return;

	if (clipped.XPosition == vscreen_rect.XPosition &&
		clipped.YPosition == vscreen_rect.YPosition &&
		clipped.Width == vscreen_rect.Width &&
		clipped.Height == vscreen_rect.Height)
	{
		vscreen_full_dirty = true;
		vscreen_dirty_count = 0;
		return;
	}

	// Merge with any overlapping or nearby rect (4 px margin coalesces adjacent tiles).
	constexpr int mergeMargin = 4;
	for (int i = 0; i < vscreen_dirty_count; ++i)
	{
		auto& existing = vscreen_dirty_rects[i];
		if (clipped.XPosition <= existing.XPosition + existing.Width + mergeMargin &&
			clipped.XPosition + clipped.Width + mergeMargin >= existing.XPosition &&
			clipped.YPosition <= existing.YPosition + existing.Height + mergeMargin &&
			clipped.YPosition + clipped.Height + mergeMargin >= existing.YPosition)
		{
			maths::enclosing_box(&existing, &clipped, &existing);
			return;
		}
	}

	if (vscreen_dirty_count < MaxVScreenDirtyRects)
	{
		vscreen_dirty_rects[vscreen_dirty_count++] = clipped;
	}
	else
	{
		// Collapse into a single enclosing box to keep upload calls bounded.
		auto merged = clipped;
		for (int i = 0; i < vscreen_dirty_count; ++i)
			maths::enclosing_box(&merged, &vscreen_dirty_rects[i], &merged);
		vscreen_dirty_rects[0] = merged;
		vscreen_dirty_count = 1;
	}
}

void render::vscreen_modified(const rectangle_type& rect)
{
	vscreen_modified(rect.XPosition, rect.YPosition, rect.Width, rect.Height);
}

void render::invalidate_vscreen()
{
	vscreen_full_dirty = true;
	vscreen_dirty_count = 0;
}

void render::update()
{
	if (many_dirty == 0 && !balls_dirty)
		return;

	unpaint_balls();

	// Clip dirty sprites with vScreen, clear clipping (dirty) rectangles 
	for (int index = 0; index < many_dirty; ++index)
	{
		bool clearSprite = false;
		auto curSprite = dirty_list[index];
		switch (curSprite->VisualType)
		{
		case VisualTypes::Sprite:
			if (curSprite->DirtyRectPrev.Width > 0)
				maths::enclosing_box(&curSprite->DirtyRectPrev, &curSprite->BmpRect, &curSprite->DirtyRect);

			if (maths::rectangle_clip(&curSprite->DirtyRect, &vscreen_rect, &curSprite->DirtyRect))
				clearSprite = true;
			else
				curSprite->DirtyRect.Width = -1;
			break;
		case VisualTypes::None:
			if (maths::rectangle_clip(&curSprite->BmpRect, &vscreen_rect, &curSprite->DirtyRect))
				clearSprite = !curSprite->Bmp;
			else
				curSprite->DirtyRect.Width = -1;
			break;
		default: break;
		}

		if (clearSprite)
		{
			auto yPos = curSprite->DirtyRect.YPosition;
			auto width = curSprite->DirtyRect.Width;
			auto xPos = curSprite->DirtyRect.XPosition;
			auto height = curSprite->DirtyRect.Height;
			zdrv::fill(&zscreen, width, height, xPos, yPos, 0xFFFF);
			if (background_bitmap)
				gdrv::copy_bitmap(&vscreen, width, height, xPos, yPos, background_bitmap, xPos, yPos);
			else
				gdrv::fill_bitmap(&vscreen, width, height, xPos, yPos, 0);
			vscreen_modified(curSprite->DirtyRect);
		}
	}

	// Paint dirty rectangles of dirty sprites
	for (int index = 0; index < many_dirty; ++index)
	{
		auto sprite = dirty_list[index];
		if (sprite->DirtyRect.Width > 0 && (sprite->VisualType == VisualTypes::None || sprite->VisualType ==
			VisualTypes::Sprite))
		{
			repaint(sprite);
			vscreen_modified(sprite->DirtyRect);
		}
	}

	paint_balls();

	// In the original, this used to blit dirty sprites and balls
	for (int index = 0; index < many_dirty; ++index)
	{
		auto sprite = dirty_list[index];
		sprite->DirtyFlag = false;
		sprite->DirtyRectPrev = sprite->DirtyRect;
		if (sprite->UnknownFlag != 0)
			remove_sprite(sprite);
	}

	many_dirty = 0;
	balls_dirty = false;
}

void render::sprite_modified(render_sprite_type_struct* sprite)
{
	if (sprite->VisualType == VisualTypes::Ball)
	{
		balls_dirty = true;
		return;
	}
	if (!sprite->DirtyFlag && many_dirty < 999)
	{
		sprite->DirtyFlag = true;
		dirty_list[many_dirty++] = sprite;
	}
}

render_sprite_type_struct* render::create_sprite(VisualTypes visualType, gdrv_bitmap8* bmp, zmap_header_type* zMap,
                                                 int xPosition, int yPosition, rectangle_type* rect)
{
	auto sprite = memory::allocate<render_sprite_type_struct>();
	if (!sprite)
		return nullptr;
	sprite->BmpRect.YPosition = yPosition;
	sprite->BmpRect.XPosition = xPosition;
	sprite->Bmp = bmp;
	sprite->VisualType = visualType;
	sprite->UnknownFlag = 0;
	sprite->DirtyFlag = false;
	sprite->SpriteArray = nullptr;
	sprite->SpriteCount = 0;
	sprite->DirtyRect = rectangle_type{};
	if (rect)
	{
		sprite->BoundingRect = *rect;
	}
	else
	{
		sprite->BoundingRect.Width = -1;
		sprite->BoundingRect.Height = -1;
		sprite->BoundingRect.XPosition = 0;
		sprite->BoundingRect.YPosition = 0;
	}
	if (bmp)
	{
		sprite->BmpRect.Width = bmp->Width;
		sprite->BmpRect.Height = bmp->Height;
	}
	else
	{
		sprite->BmpRect.Width = 0;
		sprite->BmpRect.Height = 0;
	}
	sprite->ZMap = zMap;
	sprite->ZMapOffestX = 0;
	sprite->ZMapOffestY = 0;
	if (!zMap && visualType != VisualTypes::Ball)
	{
		sprite->ZMap = background_zmap;
		sprite->ZMapOffestY = xPosition - zmap_offset;
		sprite->ZMapOffestX = yPosition - zmap_offsetY;
	}
	sprite->DirtyRectPrev = sprite->BmpRect;
	if (visualType == VisualTypes::Ball)
	{
		ball_list[many_balls++] = sprite;
		balls_dirty = true;
	}
	else
	{
		sprite_list[many_sprites++] = sprite;
		sprite_modified(sprite);
	}
	return sprite;
}


void render::remove_sprite(render_sprite_type_struct* sprite)
{
	int index = 0;
	if (many_sprites > 0)
	{
		while (sprite_list[index] != sprite)
		{
			if (++index >= many_sprites)
				return;
		}
		while (index < many_sprites)
		{
			sprite_list[index] = sprite_list[index + 1];
			++index;
		}
		many_sprites--;
		if (sprite->SpriteArray)
			memory::free(sprite->SpriteArray);
		memory::free(sprite);
	}
}

void render::remove_ball(struct render_sprite_type_struct* ball)
{
	int index = 0;
	if (many_balls > 0)
	{
		while (ball_list[index] != ball)
		{
			if (++index >= many_balls)
				return;
		}
		while (index < many_balls)
		{
			ball_list[index] = ball_list[index + 1];
			++index;
		}
		many_balls--;
		balls_dirty = true;
		memory::free(ball);
	}
}

void render::sprite_set(render_sprite_type_struct* sprite, gdrv_bitmap8* bmp, zmap_header_type* zMap, int xPos,
                        int yPos)
{
	if (sprite)
	{
		sprite->BmpRect.XPosition = xPos;
		sprite->BmpRect.YPosition = yPos;
		sprite->Bmp = bmp;
		if (bmp)
		{
			sprite->BmpRect.Width = bmp->Width;
			sprite->BmpRect.Height = bmp->Height;
		}
		sprite->ZMap = zMap;
		sprite_modified(sprite);
	}
}

void render::sprite_set_bitmap(render_sprite_type_struct* sprite, gdrv_bitmap8* bmp)
{
	if (sprite && sprite->Bmp != bmp)
	{
		sprite->Bmp = bmp;
		if (bmp)
		{
			sprite->BmpRect.Width = bmp->Width;
			sprite->BmpRect.Height = bmp->Height;
		}
		sprite_modified(sprite);
	}
}

void render::set_background_zmap(struct zmap_header_type* zMap, int offsetX, int offsetY)
{
	background_zmap = zMap;
	zmap_offset = offsetX;
	zmap_offsetY = offsetY;
}

void render::ball_set(render_sprite_type_struct* sprite, gdrv_bitmap8* bmp, float depth, int xPos, int yPos)
{
	if (sprite)
	{
		int16_t newDepth;
		if (depth >= zmin)
		{
			float depth2 = (depth - zmin) * zscaler;
			if (depth2 <= zmax)
				newDepth = static_cast<int16_t>(depth2);
			else
				newDepth = -1;
		}
		else
		{
			newDepth = 0;
		}

		bool changed = sprite->Bmp != bmp || sprite->Depth != newDepth;
		if (bmp)
		{
			if (sprite->BmpRect.XPosition != xPos || sprite->BmpRect.YPosition != yPos ||
				sprite->BmpRect.Width != bmp->Width || sprite->BmpRect.Height != bmp->Height)
				changed = true;
			sprite->BmpRect.XPosition = xPos;
			sprite->BmpRect.YPosition = yPos;
			sprite->BmpRect.Width = bmp->Width;
			sprite->BmpRect.Height = bmp->Height;
		}
		sprite->Bmp = bmp;
		sprite->Depth = newDepth;
		if (changed)
			balls_dirty = true;
	}
}

void render::repaint(struct render_sprite_type_struct* sprite)
{
	rectangle_type clipRect{};
	if (!sprite->SpriteArray)
		return;
	for (int index = 0; index < sprite->SpriteCount; index++)
	{
		auto refSprite = sprite->SpriteArray[index];
		if (!refSprite->UnknownFlag && refSprite->Bmp)
		{
			if (maths::rectangle_clip(&refSprite->BmpRect, &sprite->DirtyRect, &clipRect))
				zdrv::paint(
					clipRect.Width,
					clipRect.Height,
					&vscreen,
					clipRect.XPosition,
					clipRect.YPosition,
					&zscreen,
					clipRect.XPosition,
					clipRect.YPosition,
					refSprite->Bmp,
					clipRect.XPosition - refSprite->BmpRect.XPosition,
					clipRect.YPosition - refSprite->BmpRect.YPosition,
					refSprite->ZMap,
					clipRect.XPosition + refSprite->ZMapOffestY - refSprite->BmpRect.XPosition,
					clipRect.YPosition + refSprite->ZMapOffestX - refSprite->BmpRect.YPosition);
		}
	}
}


void render::paint_balls()
{
	// Sort ball sprites by depth
	for (auto i = 0; i < many_balls; i++)
	{
		for (auto j = i; j < many_balls / 2; ++j)
		{
			auto ballA = ball_list[j];
			auto ballB = ball_list[i];
			if (ballB->Depth > ballA->Depth)
			{
				ball_list[i] = ballA;
				ball_list[j] = ballB;
			}
		}
	}

	// For balls that clip vScreen: save original vScreen contents and paint ball bitmap.
	for (auto index = 0; index < many_balls; ++index)
	{
		auto ball = ball_list[index];
		auto dirty = &ball->DirtyRect;
		if (ball->Bmp && maths::rectangle_clip(&ball->BmpRect, &vscreen_rect, &ball->DirtyRect))
		{
			int xPos = dirty->XPosition;
			int yPos = dirty->YPosition;
			gdrv::copy_bitmap(&ball_bitmap[index], dirty->Width, dirty->Height, 0, 0, &vscreen, xPos, yPos);
			zdrv::paint_flat(
				dirty->Width,
				dirty->Height,
				&vscreen,
				xPos,
				yPos,
				&zscreen,
				xPos,
				yPos,
				ball->Bmp,
				xPos - ball->BmpRect.XPosition,
				yPos - ball->BmpRect.YPosition,
				ball->Depth);
			vscreen_modified(*dirty);
		}
		else
		{
			dirty->Width = -1;
		}
	}
}

void render::unpaint_balls()
{
	// Restore portions of vScreen saved during previous paint_balls call.
	for (int index = many_balls - 1; index >= 0; index--)
	{
		auto curBall = ball_list[index];
		if (curBall->DirtyRect.Width > 0)
		{
			gdrv::copy_bitmap(
				&vscreen,
				curBall->DirtyRect.Width,
				curBall->DirtyRect.Height,
				curBall->DirtyRect.XPosition,
				curBall->DirtyRect.YPosition,
				&ball_bitmap[index],
				0,
				0);
			vscreen_modified(curBall->DirtyRect);
		}

		curBall->DirtyRectPrev = curBall->DirtyRect;
	}
}

void render::shift(int offsetX, int offsetY)
{
	offset_x += offsetX;
	offset_y += offsetY;
}

void render::build_occlude_list()
{
	++memory::critical_allocation;
	render_sprite_type_struct** spriteArr = nullptr;
	for (int index = 0; index < many_sprites; ++index)
	{
		auto mainSprite = sprite_list[index];
		if (mainSprite->SpriteArray)
		{
			memory::free(mainSprite->SpriteArray);
			mainSprite->SpriteArray = nullptr;
			mainSprite->SpriteCount = 0;
		}

		if (!mainSprite->UnknownFlag && mainSprite->BoundingRect.Width != -1)
		{
			if (!spriteArr)
				spriteArr = memory::allocate<render_sprite_type_struct*>(1000);

			int occludeCount = 0;
			for (int i = 0; i < many_sprites; ++i)
			{
				auto refSprite = sprite_list[i];
				if (!refSprite->UnknownFlag
					&& refSprite->BoundingRect.Width != -1
					&& maths::rectangle_clip(&mainSprite->BoundingRect, &refSprite->BoundingRect, nullptr)
					&& spriteArr)
				{
					spriteArr[occludeCount++] = refSprite;
				}
			}

			if (!mainSprite->UnknownFlag && mainSprite->Bmp && occludeCount < 2)
				occludeCount = 0;
			if (occludeCount)
			{
				mainSprite->SpriteArray = memory::realloc(spriteArr, sizeof(void*) * occludeCount);
				mainSprite->SpriteCount = occludeCount;
				spriteArr = nullptr;
			}
		}
	}

	if (spriteArr)
		memory::free(spriteArr);

	--memory::critical_allocation;
}

void render::SpriteViewer(bool* show)
{
	static const char* BitmapTypes[] =
	{
		"None",
		"RawBitmap",
		"DibBitmap",
		"Spliced",
	};
	static float scale = 1.0f;
	auto uv_min = ImVec2(0.0f, 0.0f); // Top-left
	auto uv_max = ImVec2(1.0f, 1.0f); // Lower-right
	auto tint_col = ImVec4(1.0f, 1.0f, 1.0f, 1.0f); // No tint
	auto border_col = ImVec4(1.0f, 1.0f, 1.0f, 0.5f); // 50% opaque white

	if (ImGui::Begin("Sprite viewer", show, ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_MenuBar))
	{
		if (ImGui::BeginMenuBar())
		{
			ImGui::SliderFloat("Sprite scale", &scale, 0.1f, 10.0f, "scale = %.3f");
			ImGui::EndMenuBar();
		}

		for (const auto group : pb::record_table->Groups)
		{
			bool emptyGroup = true;
			for (int i = 0; i <= 2; i++)
			{
				auto bmp = group->GetBitmap(i);
				if (bmp)
				{
					emptyGroup = false;
					break;
				}
			}
			if (emptyGroup)
				continue;

			ImGui::Text("Group: %d, name:%s", group->GroupId, group->GroupName.c_str());
			for (int i = 0; i <= 2; i++)
			{
				auto bmp = group->GetBitmap(i);
				if (!bmp)
					continue;

				auto type = BitmapTypes[static_cast<char>(bmp->BitmapType)];
				ImGui::Text("type:%s, size:%d, resolution: %dx%d, offset:%dx%d", type,
				            bmp->Resolution,
				            bmp->Width, bmp->Height, bmp->XPosition, bmp->YPosition);
			}

			for (int same = 0, i = 0; i <= 2; i++)
			{
				auto bmp = group->GetBitmap(i);
				if (!bmp)
					continue;

				gdrv::CreatePreview(*bmp);
				if (bmp->Texture)
				{
					if (!same)
						same = true;
					else
						ImGui::SameLine();

					ImGui::Image(bmp->Texture, ImVec2(bmp->Width * scale, bmp->Height * scale),
					             uv_min, uv_max, tint_col, border_col);
				}
			}

			for (int same = 0, i = 0; i <= 2; i++)
			{
				auto zMap = group->GetZMap(i);
				if (!zMap)
					continue;

				zdrv::CreatePreview(*zMap);
				if (zMap->Texture)
				{
					if (!same)
						same = true;
					else
						ImGui::SameLine();
					ImGui::Image(zMap->Texture, ImVec2(zMap->Width * scale, zMap->Height * scale),
					             uv_min, uv_max, tint_col, border_col);
				}
			}
		}
	}
	ImGui::End();
}

void render::BlitVScreen()
{
	if (vscreen_full_dirty)
	{
		SDL_UpdateTexture(vScreenTex, nullptr, vscreen.BmpBufPtr1, vscreen.Stride * sizeof(ColorRgba));
		vscreen_full_dirty = false;
		vscreen_dirty_count = 0;
		return;
	}

	for (int i = 0; i < vscreen_dirty_count; ++i)
	{
		const auto& r = vscreen_dirty_rects[i];
		SDL_Rect sdlRect{r.XPosition, r.YPosition, r.Width, r.Height};
		SDL_UpdateTexture(
			vScreenTex,
			&sdlRect,
			&vscreen.BmpBufPtr1[r.YPosition * vscreen.Stride + r.XPosition],
			vscreen.Stride * sizeof(ColorRgba));
	}
	vscreen_dirty_count = 0;
}

void render::PresentVScreen()
{
	BlitVScreen();
	if ((offset_x == 0 && offset_y == 0) || !pb::MainTable)
	{
		SDL_RenderCopy(winmain::Renderer, vScreenTex, nullptr, &DestinationRect);
		return;
	}

	// Render the nudged playfield and unshifted sidebar directly on the GPU.
	auto tableWidth = pb::MainTable->Width;
	auto scoreWidth = vscreen.Width - tableWidth;
	auto srcX = offset_x < 0 ? -offset_x : 0;
	auto dstX = offset_x > 0 ? offset_x : 0;
	auto srcY = offset_y < 0 ? -offset_y : 0;
	auto dstY = offset_y > 0 ? offset_y : 0;
	auto copyW = tableWidth - std::abs(offset_x);
	auto copyH = vscreen.Height - std::abs(offset_y);

	auto scaleX = static_cast<float>(DestinationRect.w) / vscreen.Width;
	auto scaleY = static_cast<float>(DestinationRect.h) / vscreen.Height;

#if SDL_VERSION_ATLEAST(2, 0, 10)
	if (copyW > 0 && copyH > 0)
	{
		SDL_Rect tableSrc{srcX, srcY, copyW, copyH};
		SDL_FRect tableDst{
			DestinationRect.x + dstX * scaleX,
			DestinationRect.y + dstY * scaleY,
			copyW * scaleX,
			copyH * scaleY
		};
		SDL_RenderCopyF(winmain::Renderer, vScreenTex, &tableSrc, &tableDst);
	}
	if (scoreWidth > 0)
	{
		SDL_Rect scoreSrc{tableWidth, 0, scoreWidth, vscreen.Height};
		SDL_FRect scoreDst{
			DestinationRect.x + tableWidth * scaleX,
			static_cast<float>(DestinationRect.y),
			scoreWidth * scaleX,
			static_cast<float>(DestinationRect.h)
		};
		SDL_RenderCopyF(winmain::Renderer, vScreenTex, &scoreSrc, &scoreDst);
	}
#else
	if (copyW > 0 && copyH > 0)
	{
		SDL_Rect tableSrc{srcX, srcY, copyW, copyH};
		SDL_Rect tableDst{
			DestinationRect.x + static_cast<int>(std::round(dstX * scaleX)),
			DestinationRect.y + static_cast<int>(std::round(dstY * scaleY)),
			static_cast<int>(std::round(copyW * scaleX)),
			static_cast<int>(std::round(copyH * scaleY))
		};
		SDL_RenderCopy(winmain::Renderer, vScreenTex, &tableSrc, &tableDst);
	}
	if (scoreWidth > 0)
	{
		SDL_Rect scoreSrc{tableWidth, 0, scoreWidth, vscreen.Height};
		auto scoreDstX = DestinationRect.x + static_cast<int>(std::round(tableWidth * scaleX));
		SDL_Rect scoreDst{
			scoreDstX,
			DestinationRect.y,
			DestinationRect.x + DestinationRect.w - scoreDstX,
			DestinationRect.h
		};
		SDL_RenderCopy(winmain::Renderer, vScreenTex, &scoreSrc, &scoreDst);
	}
#endif
}
