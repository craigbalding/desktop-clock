#include "renderer.h"
#include "world_clock.h"
#include "world_format.h"
#include <stdio.h>
#include <algorithm>
#include <cmath>

// Fraction of the window width the world row may occupy.
static const float WORLD_ROW_WIDTH_SHARE = 0.95f;

void FormatWeekdayAndDay(const SYSTEMTIME& local, wchar_t* out, size_t length) {
    static const wchar_t* const weekdays[] = { L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat" };
    swprintf(out, length, L"%ls %u", weekdays[local.wDayOfWeek], (unsigned)local.wDay);
}

bool BuildWorldRow(const ClockSettings& s, const SYSTEMTIME& local,
                   wchar_t* out, size_t outLen) {
    wchar_t entries[WORLD_ZONE_COUNT][64];
    bool any = false;

    for (int i = 0; i < WORLD_ZONE_COUNT; i++) {
        entries[i][0] = L'\0';
        SYSTEMTIME zone;
        if (!GetZoneTime(s.worldTz[i], &zone)) continue;

        wchar_t displayName[128] = L"";
        GetZoneDisplayName(s.worldTz[i], displayName, 128);
        wchar_t label[WORLD_LABEL_MAX + 1];
        ResolveLabel(s.worldLabel[i], displayName, label, WORLD_LABEL_MAX + 1);

        int offset = DayOffset(local.wYear, local.wMonth, local.wDay,
                               zone.wYear, zone.wMonth, zone.wDay);
        FormatWorldEntry(entries[i], 64, label, zone.wHour, zone.wMinute,
                         s.timeFormat == TIME_12H, offset);
        any = true;
    }

    if (!any) return false;
    JoinWorldEntries(entries[0], entries[1], out, outLen);
    return true;
}

ClockRenderer::ClockRenderer() : m_gdiplusToken(0), m_initialized(false) {
}

ClockRenderer::~ClockRenderer() {
    if (m_initialized) {
        GdiplusShutdown(m_gdiplusToken);
    }
}

bool ClockRenderer::Initialize() {
    if (m_initialized) {
        return true;
    }
    
    GdiplusStartupInput gdiplusStartupInput;
    Status status = GdiplusStartup(&m_gdiplusToken, &gdiplusStartupInput, NULL);
    
    if (status == Ok) {
        m_initialized = true;
        return true;
    }
    
    return false;
}

void ClockRenderer::FormatTimeString(wchar_t* buffer, size_t bufferSize, 
                                     const SYSTEMTIME* st, const ClockSettings& settings) {
    if (settings.timeFormat == TIME_12H) {
        // 12-hour format with AM/PM
        int hour = st->wHour % 12;
        if (hour == 0) hour = 12;
        
        if (settings.showSeconds) {
            swprintf(buffer, bufferSize, L"%d:%02d:%02d %s", 
                    hour, st->wMinute, st->wSecond,
                    st->wHour >= 12 ? L"PM" : L"AM");
        } else {
            swprintf(buffer, bufferSize, L"%d:%02d %s",
                    hour, st->wMinute,
                    st->wHour >= 12 ? L"PM" : L"AM");
        }
    } else {
        // 24-hour format
        if (settings.showSeconds) {
            swprintf(buffer, bufferSize, L"%02d:%02d:%02d",
                    st->wHour, st->wMinute, st->wSecond);
        } else {
            swprintf(buffer, bufferSize, L"%02d:%02d",
                    st->wHour, st->wMinute);
        }
    }
}

int ClockRenderer::CalculateFontSize(const RECT* rect, FontSize fontSize) {
    // Base sizes for each font size setting
    int baseSizes[] = { 24, 36, 48 }; // Small, Medium, Large
    int baseSize = baseSizes[fontSize];
    
    // Calculate window height
    int windowHeight = rect->bottom - rect->top;
    
    // Scale font based on window height
    // Base calculation assumes 80 pixel height for base size
    int scaledSize = (windowHeight * baseSize) / 80;
    
    // Clamp to reasonable bounds
    if (scaledSize < 16) scaledSize = 16;
    if (scaledSize > 200) scaledSize = 200;
    
    return scaledSize;
}

RectF ClockRenderer::CenterText(Graphics& graphics, Font& font, 
                                const wchar_t* text, const RECT* rect) {
    // Measure the text
    RectF layoutRect(0, 0, (REAL)(rect->right - rect->left), 
                     (REAL)(rect->bottom - rect->top));
    RectF boundingBox;
    
    graphics.MeasureString(text, -1, &font, layoutRect, 
                          StringFormat::GenericDefault(), &boundingBox);
    
    // Calculate centered position
    REAL x = ((REAL)(rect->right - rect->left) - boundingBox.Width) / 2.0f;
    REAL y = ((REAL)(rect->bottom - rect->top) - boundingBox.Height) / 2.0f;
    
    // Ensure non-negative coordinates
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    
    // Offset into the target rect (a no-op for the full client rect).
    return RectF(std::round(x) + rect->left, std::round(y) + rect->top,
                 std::ceil(boundingBox.Width), std::ceil(boundingBox.Height));
}

static void DrawBackground(Graphics& graphics, const RECT& rect, BYTE opacity) {
    if (!opacity) return;
    const REAL diameter = (std::min)(10.0f, (REAL)(std::min)(rect.right - rect.left, rect.bottom - rect.top));
    if (diameter <= 0) return;

    GraphicsPath outline;
    REAL right = rect.right - diameter;
    REAL bottom = rect.bottom - diameter;
    outline.AddArc((REAL)rect.left, (REAL)rect.top, diameter, diameter, 180, 90);
    outline.AddArc(right, (REAL)rect.top, diameter, diameter, 270, 90);
    outline.AddArc(right, bottom, diameter, diameter, 0, 90);
    outline.AddArc((REAL)rect.left, bottom, diameter, diameter, 90, 90);
    outline.CloseFigure();
    SolidBrush black(Color(opacity, 0, 0, 0));
    graphics.FillPath(&black, &outline);
}

int ClockRenderer::Render(BYTE* pixels, const RECT* rect, const ClockSettings& settings) {
    if (!m_initialized) {
        return rect->left;
    }
    
    // UpdateLayeredWindow expects premultiplied BGRA in the top-down DIB.
    int pixelWidth = rect->right - rect->left;
    Bitmap surface(pixelWidth, rect->bottom - rect->top, pixelWidth * 4,
                   PixelFormat32bppPARGB, pixels);
    Graphics graphics(&surface);
    graphics.SetPageUnit(UnitPixel);
    graphics.SetSmoothingMode(SmoothingModeAntiAlias);
    graphics.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    
    graphics.Clear(Color(0, 0, 0, 0));
    if (!settings.showWeekdayAndDay) {
        DrawBackground(graphics, *rect, settings.transparency);
    }

    // Get current time
    SYSTEMTIME st;
    GetLocalTime(&st);
    
    // Format time string
    wchar_t timeStr[32];
    FormatTimeString(timeStr, 32, &st, settings);
    
    // With world clocks configured, the main time takes the top share of the
    // window (settings.worldSplit percent) and the world row the rest. Otherwise the layout is unchanged.
    wchar_t worldRow[160];
    bool showWorld = BuildWorldRow(settings, st, worldRow, 160);
    
    RECT mainRect = *rect;
    RECT worldRect = *rect;
    if (showWorld) {
        int clientHeight = rect->bottom - rect->top;
        mainRect.bottom = rect->top + SplitMainHeight(clientHeight, settings.worldSplit);
        worldRect.top = mainRect.bottom;
    }
    
    // Calculate font size based on (main row) size
    int fontSize = CalculateFontSize(&mainRect, settings.fontSize);
    
    // Create font with user-selected font name
    Font font(settings.fontName, (REAL)fontSize, FontStyleRegular, UnitPixel);
    
    // Create brush with color and text alpha (separate from background transparency)
    Color color(settings.textAlpha,
               GetRValue(settings.textColor),
               GetGValue(settings.textColor),
               GetBValue(settings.textColor));
    SolidBrush brush(color);
    
    if (settings.showWeekdayAndDay) {
        wchar_t date[32];
        FormatWeekdayAndDay(st, date, _countof(date));
        const REAL width = (REAL)(mainRect.right - mainRect.left);
        const REAL height = (REAL)(mainRect.bottom - mainRect.top);
        if (width <= 0 || height <= 0) return rect->left;

        StringFormat alignRight(StringFormat::GenericTypographic());
        alignRight.SetFormatFlags(alignRight.GetFormatFlags() | StringFormatFlagsNoWrap);
        alignRight.SetAlignment(StringAlignmentFar);
        const REAL ratio = 2.0f / 3.0f;
        Font dateProbe(settings.fontName, fontSize * ratio, FontStyleRegular, UnitPixel);
        RectF timeBounds, dateBounds;
        PointF origin(0, 0);
        graphics.MeasureString(timeStr, -1, &font, origin, &alignRight, &timeBounds);
        graphics.MeasureString(date, -1, &dateProbe, origin, &alignRight, &dateBounds);
        REAL groupHeight = font.GetHeight(&graphics) + dateProbe.GetHeight(&graphics);
        REAL widest = (std::max)(timeBounds.Width, dateBounds.Width);
        if (widest <= 0 || groupHeight <= 0) return rect->left;
        const REAL padding = (std::min)(std::floor(width / 4), (std::max)(2.0f, std::round(fontSize * 0.20f)));
        const REAL available = width - 2 * padding;
        REAL scale = (std::min)(1.0f, (std::min)(available / widest, height / groupHeight));
        REAL timePx = (std::max)(1.0f, std::floor(fontSize * scale));
        REAL datePx = (std::max)(1.0f, std::round(timePx * ratio));
        Font timeFont(settings.fontName, timePx, FontStyleRegular, UnitPixel);
        Font dateFont(settings.fontName, datePx, FontStyleRegular, UnitPixel);
        graphics.MeasureString(timeStr, -1, &timeFont, origin, &alignRight, &timeBounds);
        graphics.MeasureString(date, -1, &dateFont, origin, &alignRight, &dateBounds);
        REAL contentWidth = (std::max)(timeBounds.Width, dateBounds.Width);
        groupHeight = timeFont.GetHeight(&graphics) + dateFont.GetHeight(&graphics);
        REAL worldSize = 1;
        if (showWorld) {
            REAL band = (REAL)(worldRect.bottom - worldRect.top);
            REAL desired = WorldRowDesiredPx(band);
            Font probe(settings.fontName, desired, FontStyleRegular, UnitPixel);
            RectF bounds;
            graphics.MeasureString(worldRow, -1, &probe, origin, &alignRight, &bounds);
            worldSize = std::floor(WorldRowFontPx(band, bounds.Width, available));
            contentWidth = (std::max)(contentWidth, bounds.Width * worldSize / desired);
        }
        int left = (std::max)((int)rect->left, (int)std::floor(mainRect.right - contentWidth - 2 * padding));
        RECT panel = *rect;
        panel.left = left;
        DrawBackground(graphics, panel, settings.transparency);
        PointF anchor(mainRect.right - padding, mainRect.top + std::round((height - groupHeight) / 2));
        graphics.DrawString(date, -1, &dateFont, anchor, &alignRight, &brush);
        anchor.Y += std::round(dateFont.GetHeight(&graphics));
        graphics.DrawString(timeStr, -1, &timeFont, anchor, &alignRight, &brush);
        if (showWorld) {
            Font worldFont(settings.fontName, worldSize, FontStyleRegular, UnitPixel);
            alignRight.SetLineAlignment(StringAlignmentCenter);
            alignRight.SetTrimming(StringTrimmingEllipsisCharacter);
            RectF row(left + padding, (REAL)worldRect.top, mainRect.right - left - 2 * padding,
                      (REAL)(worldRect.bottom - worldRect.top));
            graphics.DrawString(worldRow, -1, &worldFont, row, &alignRight, &brush);
        }
        return left;
    }

    // Center and draw text
    RectF layoutRect = CenterText(graphics, font, timeStr, &mainRect);
    
    if (!showWorld) {
        graphics.DrawString(timeStr, -1, &font, layoutRect,
                           StringFormat::GenericDefault(), &brush);
        return rect->left;
    }
    
    // Size the world row to its band, then shrink it to fit the width.
    float band = (float)(worldRect.bottom - worldRect.top);
    float desired = WorldRowDesiredPx(band);
    
    Font probe(settings.fontName, desired, FontStyleRegular, UnitPixel);
    RectF unbounded(0, 0, 100000.0f, 100000.0f);
    RectF measured;
    graphics.MeasureString(worldRow, -1, &probe, unbounded,
                          StringFormat::GenericDefault(), &measured);
    
    float available = (rect->right - rect->left) * WORLD_ROW_WIDTH_SHARE;
    float worldSize = std::floor(WorldRowFontPx(band, measured.Width, available));
    
    // Single line, never wrapped: if it still can't fit at the floor
    // size it is trimmed with an ellipsis rather than spilling over.
    StringFormat noWrap(StringFormat::GenericDefault());
    noWrap.SetFormatFlags(noWrap.GetFormatFlags() | StringFormatFlagsNoWrap);
    noWrap.SetTrimming(StringTrimmingEllipsisCharacter);
    
    Font worldFont(settings.fontName, worldSize, FontStyleRegular, UnitPixel);
    RectF worldLayout = CenterText(graphics, worldFont, worldRow, &worldRect);
    
    // The split sets each row's font size; vertically the two rows are
    // stacked with the world row right under the main time's baseline and
    // centered together, so there is no empty band between them.
    FontFamily family;
    font.GetFamily(&family);
    float mainBaseline = font.GetSize() * family.GetCellAscent(FontStyleRegular) /
                         family.GetEmHeight(FontStyleRegular);
    StackRows((REAL)rect->top, (REAL)(rect->bottom - rect->top), mainBaseline,
              worldLayout.Height, &layoutRect.Y, &worldLayout.Y);
    
    layoutRect.Y = std::round(layoutRect.Y);
    worldLayout.Y = std::round(worldLayout.Y);
    graphics.DrawString(timeStr, -1, &font, layoutRect,
                       StringFormat::GenericDefault(), &brush);
    graphics.DrawString(worldRow, -1, &worldFont, worldLayout, &noWrap, &brush);
    return rect->left;
}

// Made with Bob
