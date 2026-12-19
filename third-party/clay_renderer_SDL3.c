#include "clay.h"
#include <SDL3/SDL_main.h>
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <SDL3_image/SDL_image.h>

typedef struct {
    SDL_Renderer *renderer;
    TTF_TextEngine *textEngine;
    TTF_Font **fonts;
} Clay_SDL3RendererData;

/* Global for convenience. Even in 4K this is enough for smooth curves (low radius or rect size coupled with
- no AA or low resolution might make it appear as jagged curves) */
static int NUM_CIRCLE_SEGMENTS = 24;

typedef struct {
    float cx, cy, r;
    float nx, ny;
    bool isSharp;
} SDL_Clay_PerimeterSample;

static int SDL_Clay_BuildPerimeter(const SDL_FRect rect, const Clay_CornerRadius cornerRadius, SDL_Clay_PerimeterSample *outSamples) {
    const float minRadius = SDL_min(rect.w, rect.h) * 0.5f;
    const float rTL = SDL_min(SDL_max(cornerRadius.topLeft, 0.0f), minRadius);
    const float rTR = SDL_min(SDL_max(cornerRadius.topRight, 0.0f), minRadius);
    const float rBR = SDL_min(SDL_max(cornerRadius.bottomRight, 0.0f), minRadius);
    const float rBL = SDL_min(SDL_max(cornerRadius.bottomLeft, 0.0f), minRadius);

    const float maxRadius = SDL_max(SDL_max(rTL, rTR), SDL_max(rBR, rBL));
    int numCircleSegments = SDL_max(NUM_CIRCLE_SEGMENTS, (int)(maxRadius * 1.5f));
    if (numCircleSegments > 48) {
        numCircleSegments = 48;
    }

    const struct {
        float cx, cy, r, startAngle, sharpNx, sharpNy;
    } corners[4] = {
        { rect.x + rTL,          rect.y + rTL,          rTL, SDL_PI_F,        -1.0f, -1.0f },
        { rect.x + rect.w - rTR, rect.y + rTR,          rTR, 1.5f * SDL_PI_F,  1.0f, -1.0f },
        { rect.x + rect.w - rBR, rect.y + rect.h - rBR, rBR, 0.0f,             1.0f,  1.0f },
        { rect.x + rBL,          rect.y + rect.h - rBL, rBL, 0.5f * SDL_PI_F, -1.0f,  1.0f }
    };

    const float step = (SDL_PI_F * 0.5f) / (float)numCircleSegments;
    int count = 0;

    for (int c = 0; c < 4; c++) {
        if (corners[c].r <= 0.0f) {
            outSamples[count++] = (SDL_Clay_PerimeterSample){
                .cx = corners[c].cx,
                .cy = corners[c].cy,
                .r = 0.0f,
                .nx = corners[c].sharpNx,
                .ny = corners[c].sharpNy,
                .isSharp = true
            };
        } else {
            for (int i = 0; i <= numCircleSegments; i++) {
                const float angle = corners[c].startAngle + (float)i * step;
                outSamples[count++] = (SDL_Clay_PerimeterSample){
                    .cx = corners[c].cx,
                    .cy = corners[c].cy,
                    .r = corners[c].r,
                    .nx = SDL_cosf(angle),
                    .ny = SDL_sinf(angle),
                    .isSharp = false
                };
            }
        }
    }

    return count;
}

static SDL_FPoint SDL_Clay_OffsetPerimeterPoint(SDL_Clay_PerimeterSample s, float offset) {
    if (s.isSharp) {
        return (SDL_FPoint){ s.cx + s.nx * offset, s.cy + s.ny * offset };
    }
    const float rad = SDL_max(s.r + offset, 0.0f);
    return (SDL_FPoint){ s.cx + s.nx * rad, s.cy + s.ny * rad };
}

// Anti-aliased filled rounded rectangle rendered in a single SDL_RenderGeometry call.
static void SDL_Clay_RenderFillRoundedRect(Clay_SDL3RendererData *rendererData, const SDL_FRect rect, const Clay_CornerRadius cornerRadius, const Clay_Color _color) {
    const SDL_FColor color = { _color.r / 255.0f, _color.g / 255.0f, _color.b / 255.0f, _color.a / 255.0f };
    const SDL_FColor transparent = { color.r, color.g, color.b, 0.0f };

    SDL_Clay_PerimeterSample samples[4 * 49];
    const int sampleCount = SDL_Clay_BuildPerimeter(rect, cornerRadius, samples);

    const float innerOffset = -SDL_min(0.35f, SDL_min(rect.w, rect.h) * 0.25f);
    const float outerOffset = 0.65f;

    SDL_Vertex vertices[1 + 2 * (4 * 49)];
    int indices[(4 * 49) * 9];
    int vertexCount = 0;
    int indexCount = 0;

    vertices[vertexCount++] = (SDL_Vertex){
        { rect.x + rect.w * 0.5f, rect.y + rect.h * 0.5f },
        color,
        { 0.5f, 0.5f }
    };

    for (int i = 0; i < sampleCount; i++) {
        SDL_FPoint pIn = SDL_Clay_OffsetPerimeterPoint(samples[i], innerOffset);
        SDL_FPoint pOut = SDL_Clay_OffsetPerimeterPoint(samples[i], outerOffset);
        vertices[vertexCount++] = (SDL_Vertex){ pIn, color, { 0.0f, 0.0f } };
        vertices[vertexCount++] = (SDL_Vertex){ pOut, transparent, { 0.0f, 0.0f } };
    }

    for (int i = 0; i < sampleCount; i++) {
        const int next = (i + 1) % sampleCount;
        const int inCurr = 1 + i * 2;
        const int outCurr = inCurr + 1;
        const int inNext = 1 + next * 2;
        const int outNext = inNext + 1;

        indices[indexCount++] = 0;
        indices[indexCount++] = inCurr;
        indices[indexCount++] = inNext;

        indices[indexCount++] = inCurr;
        indices[indexCount++] = outCurr;
        indices[indexCount++] = outNext;

        indices[indexCount++] = inCurr;
        indices[indexCount++] = outNext;
        indices[indexCount++] = inNext;
    }

    SDL_RenderGeometry(rendererData->renderer, NULL, vertices, vertexCount, indices, indexCount);
}

// Anti-aliased uniform rounded border rendered as a smooth feathered ring via SDL_RenderGeometry.
static void SDL_Clay_RenderUniformRoundedBorder(Clay_SDL3RendererData *rendererData, const SDL_FRect rect, const Clay_CornerRadius cornerRadius, const float width, const Clay_Color _color) {
    const SDL_FColor color = { _color.r / 255.0f, _color.g / 255.0f, _color.b / 255.0f, _color.a / 255.0f };
    const SDL_FColor transparent = { color.r, color.g, color.b, 0.0f };

    SDL_Clay_PerimeterSample samples[4 * 49];
    const int sampleCount = SDL_Clay_BuildPerimeter(rect, cornerRadius, samples);

    const float aa = SDL_min(0.35f, width * 0.25f);
    const float offsets[4] = { aa, -aa, -width + aa, -width - aa };
    const SDL_FColor ringColors[4] = { transparent, color, color, transparent };

    SDL_Vertex vertices[4 * (4 * 49)];
    int indices[(4 * 49) * 18];
    int vertexCount = 0;
    int indexCount = 0;

    for (int i = 0; i < sampleCount; i++) {
        for (int r = 0; r < 4; r++) {
            SDL_FPoint pt = SDL_Clay_OffsetPerimeterPoint(samples[i], offsets[r]);
            vertices[vertexCount++] = (SDL_Vertex){ pt, ringColors[r], { 0.0f, 0.0f } };
        }
    }

    for (int i = 0; i < sampleCount; i++) {
        const int next = (i + 1) % sampleCount;
        for (int r = 0; r < 3; r++) {
            const int a0 = i * 4 + r;
            const int a1 = i * 4 + r + 1;
            const int b0 = next * 4 + r;
            const int b1 = next * 4 + r + 1;

            indices[indexCount++] = a0;
            indices[indexCount++] = b0;
            indices[indexCount++] = b1;

            indices[indexCount++] = a0;
            indices[indexCount++] = b1;
            indices[indexCount++] = a1;
        }
    }

    SDL_RenderGeometry(rendererData->renderer, NULL, vertices, vertexCount, indices, indexCount);
}

static void SDL_Clay_RenderArc(Clay_SDL3RendererData *rendererData, const SDL_FPoint center, const float radius, const float startAngle, const float endAngle, const float thickness, const Clay_Color color) {
    SDL_SetRenderDrawColor(rendererData->renderer, color.r, color.g, color.b, color.a);

    const float radStart = startAngle * (SDL_PI_F / 180.0f);
    const float radEnd = endAngle * (SDL_PI_F / 180.0f);

    const int numCircleSegments = SDL_max(NUM_CIRCLE_SEGMENTS, (int)(radius * 1.5f)); //increase circle segments for larger circles, 1.5 is arbitrary.

    const float angleStep = (radEnd - radStart) / (float)numCircleSegments;
    const float thicknessStep = 0.4f; //arbitrary value to avoid overlapping lines. Changing THICKNESS_STEP or numCircleSegments might cause artifacts.

    for (float t = thicknessStep; t < thickness - thicknessStep; t += thicknessStep) {
        SDL_FPoint points[numCircleSegments + 1];
        const float clampedRadius = SDL_max(radius - t, 1.0f);

        for (int i = 0; i <= numCircleSegments; i++) {
            const float angle = radStart + i * angleStep;
            points[i] = (SDL_FPoint){
                    SDL_roundf(center.x + SDL_cosf(angle) * clampedRadius),
                    SDL_roundf(center.y + SDL_sinf(angle) * clampedRadius) };
        }
        SDL_RenderLines(rendererData->renderer, points, numCircleSegments + 1);
    }
}

static SDL_Rect currentClippingRectangle;
static SDL_Rect clipStack[16];
static int clipDepth = 0;

static void SDL_Clay_RenderClayCommands(Clay_SDL3RendererData *rendererData, Clay_RenderCommandArray *rcommands)
{
    clipDepth = 0;
    for (size_t i = 0; i < rcommands->length; i++) {
        Clay_RenderCommand *rcmd = Clay_RenderCommandArray_Get(rcommands, i);
        const Clay_BoundingBox bounding_box = rcmd->boundingBox;
        const SDL_FRect rect = { bounding_box.x, bounding_box.y, bounding_box.width, bounding_box.height };

        switch (rcmd->commandType) {
            case CLAY_RENDER_COMMAND_TYPE_RECTANGLE: {
                Clay_RectangleRenderData *config = &rcmd->renderData.rectangle;
                SDL_SetRenderDrawBlendMode(rendererData->renderer, SDL_BLENDMODE_BLEND);
                SDL_SetRenderDrawColor(rendererData->renderer, config->backgroundColor.r, config->backgroundColor.g, config->backgroundColor.b, config->backgroundColor.a);
                if (config->cornerRadius.topLeft > 0 || config->cornerRadius.topRight > 0 ||
                    config->cornerRadius.bottomLeft > 0 || config->cornerRadius.bottomRight > 0) {
                    SDL_Clay_RenderFillRoundedRect(rendererData, rect, config->cornerRadius, config->backgroundColor);
                } else {
                    SDL_RenderFillRect(rendererData->renderer, &rect);
                }
            } break;
            case CLAY_RENDER_COMMAND_TYPE_TEXT: {
                Clay_TextRenderData *config = &rcmd->renderData.text;
                TTF_Font *font = rendererData->fonts[config->fontId];
                TTF_SetFontSize(font, config->fontSize);
                TTF_Text *text = TTF_CreateText(rendererData->textEngine, font, config->stringContents.chars, config->stringContents.length);
                TTF_SetTextColor(text, config->textColor.r, config->textColor.g, config->textColor.b, config->textColor.a);
                TTF_DrawRendererText(text, SDL_roundf(rect.x), SDL_roundf(rect.y));
                TTF_DestroyText(text);
            } break;
            case CLAY_RENDER_COMMAND_TYPE_BORDER: {
                Clay_BorderRenderData *config = &rcmd->renderData.border;
                SDL_SetRenderDrawBlendMode(rendererData->renderer, SDL_BLENDMODE_BLEND);

                if (config->width.left > 0 &&
                    config->width.left == config->width.right &&
                    config->width.left == config->width.top &&
                    config->width.left == config->width.bottom) {
                    SDL_Clay_RenderUniformRoundedBorder(rendererData, rect, config->cornerRadius, (float)config->width.left, config->color);
                    break;
                }

                const float minRadius = SDL_min(rect.w, rect.h) / 2.0f;
                const Clay_CornerRadius clampedRadii = {
                    .topLeft = SDL_min(config->cornerRadius.topLeft, minRadius),
                    .topRight = SDL_min(config->cornerRadius.topRight, minRadius),
                    .bottomLeft = SDL_min(config->cornerRadius.bottomLeft, minRadius),
                    .bottomRight = SDL_min(config->cornerRadius.bottomRight, minRadius)
                };
                //edges
                SDL_SetRenderDrawColor(rendererData->renderer, config->color.r, config->color.g, config->color.b, config->color.a);
                if (config->width.left > 0) {
                    const float starting_y = rect.y + clampedRadii.topLeft;
                    const float length = rect.h - clampedRadii.topLeft - clampedRadii.bottomLeft;
                    SDL_FRect line = { rect.x - 1, starting_y, config->width.left, length };
                    SDL_RenderFillRect(rendererData->renderer, &line);
                }
                if (config->width.right > 0) {
                    const float starting_x = rect.x + rect.w - (float)config->width.right + 1;
                    const float starting_y = rect.y + clampedRadii.topRight;
                    const float length = rect.h - clampedRadii.topRight - clampedRadii.bottomRight;
                    SDL_FRect line = { starting_x, starting_y, config->width.right, length };
                    SDL_RenderFillRect(rendererData->renderer, &line);
                }
                if (config->width.top > 0) {
                    const float starting_x = rect.x + clampedRadii.topLeft;
                    const float length = rect.w - clampedRadii.topLeft - clampedRadii.topRight;
                    SDL_FRect line = { starting_x, rect.y - 1, length, config->width.top };
                    SDL_RenderFillRect(rendererData->renderer, &line);
                }
                if (config->width.bottom > 0) {
                    const float starting_x = rect.x + clampedRadii.bottomLeft;
                    const float starting_y = rect.y + rect.h - (float)config->width.bottom + 1;
                    const float length = rect.w - clampedRadii.bottomLeft - clampedRadii.bottomRight;
                    SDL_FRect line = { starting_x, starting_y, length, config->width.bottom };
                    SDL_SetRenderDrawColor(rendererData->renderer, config->color.r, config->color.g, config->color.b, config->color.a);
                    SDL_RenderFillRect(rendererData->renderer, &line);
                }
                //corners
                if (config->cornerRadius.topLeft > 0) {
                    const float centerX = rect.x + clampedRadii.topLeft -1;
                    const float centerY = rect.y + clampedRadii.topLeft - 1;
                    SDL_Clay_RenderArc(rendererData, (SDL_FPoint){centerX, centerY}, clampedRadii.topLeft,
                        180.0f, 270.0f, config->width.top, config->color);
                }
                if (config->cornerRadius.topRight > 0) {
                    const float centerX = rect.x + rect.w - clampedRadii.topRight;
                    const float centerY = rect.y + clampedRadii.topRight - 1;
                    SDL_Clay_RenderArc(rendererData, (SDL_FPoint){centerX, centerY}, clampedRadii.topRight,
                        270.0f, 360.0f, config->width.top, config->color);
                }
                if (config->cornerRadius.bottomLeft > 0) {
                    const float centerX = rect.x + clampedRadii.bottomLeft -1;
                    const float centerY = rect.y + rect.h - clampedRadii.bottomLeft;
                    SDL_Clay_RenderArc(rendererData, (SDL_FPoint){centerX, centerY}, clampedRadii.bottomLeft,
                        90.0f, 180.0f, config->width.bottom, config->color);
                }
                if (config->cornerRadius.bottomRight > 0) {
                    const float centerX = rect.x + rect.w - clampedRadii.bottomRight;
                    const float centerY = rect.y + rect.h - clampedRadii.bottomRight;
                    SDL_Clay_RenderArc(rendererData, (SDL_FPoint){centerX, centerY}, clampedRadii.bottomRight,
                        0.0f, 90.0f, config->width.bottom, config->color);
                }

            } break;
            case CLAY_RENDER_COMMAND_TYPE_SCISSOR_START: {
                Clay_BoundingBox boundingBox = rcmd->boundingBox;
                SDL_Rect nextClip = {
                        .x = (int)boundingBox.x,
                        .y = (int)boundingBox.y,
                        .w = (int)boundingBox.width,
                        .h = (int)boundingBox.height,
                };
                if (clipDepth > 0) {
                    SDL_Rect inter = {0};
                    if (SDL_GetRectIntersection(&clipStack[clipDepth - 1], &nextClip, &inter)) {
                        nextClip = inter;
                    } else {
                        nextClip.w = 0;
                        nextClip.h = 0;
                    }
                }
                if (clipDepth < 16) {
                    clipStack[clipDepth++] = nextClip;
                }
                currentClippingRectangle = nextClip;
                SDL_SetRenderClipRect(rendererData->renderer, &currentClippingRectangle);
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_SCISSOR_END: {
                if (clipDepth > 0) {
                    clipDepth--;
                }
                if (clipDepth > 0) {
                    currentClippingRectangle = clipStack[clipDepth - 1];
                    SDL_SetRenderClipRect(rendererData->renderer, &currentClippingRectangle);
                } else {
                    SDL_SetRenderClipRect(rendererData->renderer, NULL);
                }
                break;
            }
            case CLAY_RENDER_COMMAND_TYPE_IMAGE: {
                SDL_Texture *texture = (SDL_Texture *)rcmd->renderData.image.imageData;
                const SDL_FRect dest = {
                    SDL_roundf(rect.x),
                    SDL_roundf(rect.y),
                    SDL_roundf(rect.w),
                    SDL_roundf(rect.h)
                };
                SDL_RenderTexture(rendererData->renderer, texture, NULL, &dest);
                break;
            }
            default:
                SDL_Log("Unknown render command type: %d", rcmd->commandType);
        }
    }
}
