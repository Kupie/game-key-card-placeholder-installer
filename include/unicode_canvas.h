#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Small RGBA8 framebuffer renderer backed by pl:u shared fonts and FreeType. */
bool labCanvasInit(void);
void labCanvasExit(void);
bool labCanvasBegin(uint32_t background);
void labCanvasEnd(void);
void labCanvasRect(int x, int y, int width, int height, uint32_t color);
int labCanvasMeasure(const char *utf8, int size);
void labCanvasText(int x, int baseline, const char *utf8, int size, uint32_t color);
void labCanvasTextFit(int x, int baseline, const char *utf8, int size,
                      int max_width, uint32_t color);
