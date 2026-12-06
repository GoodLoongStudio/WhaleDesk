#include "WallpaperLibraryV2Impl.h"

namespace whaledesk::wallpaper {

int WallpaperLibraryWindow::Impl::GridClientWidth(HWND grid) const {
    RECT rc{};
    GetClientRect(grid, &rc);
    return std::max(1, RectWidth(rc));
}

int WallpaperLibraryWindow::Impl::CardWidth(HWND grid) const {
    const int width = GridClientWidth(grid);
    const int gap = CardGap();
    const bool widgets = GetDlgCtrlID(grid) == kWidgetGridId;
    const int minCard = widgets ? S(200) : S(250);
    const int maxColumns = widgets ? 4 : 3;
    const int columns = std::clamp((width + gap) / (minCard + gap), 1, maxColumns);
    return std::max(S(180), (width - gap * (columns + 1)) / columns);
}

int WallpaperLibraryWindow::Impl::CardHeight(HWND grid) const {
    const bool widgets = GetDlgCtrlID(grid) == kWidgetGridId;
    return MulDiv(CardWidth(grid), widgets ? 66 : 76, 100);
}

int WallpaperLibraryWindow::Impl::CardGap() const { return S(12); }

int WallpaperLibraryWindow::Impl::GridColumns(HWND grid) const {
    const int width = GridClientWidth(grid);
    const int gap = CardGap();
    const bool widgets = GetDlgCtrlID(grid) == kWidgetGridId;
    const int minCard = widgets ? S(200) : S(250);
    const int maxColumns = widgets ? 4 : 3;
    return std::clamp((width + gap) / (minCard + gap), 1, maxColumns);
}

int WallpaperLibraryWindow::Impl::GridContentHeight(HWND grid, bool widgets) const {
    const std::size_t count = widgets ? visibleWidgets.size() : visibleWallpapers.size();
    const int columns = GridColumns(grid);
    const int rows = count == 0 ? 0 : static_cast<int>((count + columns - 1) / columns);
    return CardGap() + rows * (CardHeight(grid) + CardGap());
}

int& WallpaperLibraryWindow::Impl::GridScrollRef(bool widgets) { return widgets ? widgetScroll : wallpaperScroll; }

int& WallpaperLibraryWindow::Impl::GridHoverRef(bool widgets) { return widgets ? widgetHover : wallpaperHover; }

void WallpaperLibraryWindow::Impl::UpdateGridScroll(HWND grid, bool widgets) {
    if (!grid) return;
    RECT rc{};
    GetClientRect(grid, &rc);
    const int pageHeight = RectHeight(rc);
    const int contentHeight = GridContentHeight(grid, widgets);
    int& offset = GridScrollRef(widgets);
    offset = std::clamp(offset, 0, std::max(0, contentHeight - pageHeight));
    SCROLLINFO info{};
    info.cbSize = sizeof(info);
    info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    info.nMin = 0;
    info.nMax = std::max(0, contentHeight - 1);
    info.nPage = static_cast<UINT>(pageHeight);
    info.nPos = offset;
    SetScrollInfo(grid, SB_VERT, &info, TRUE);
}

RECT WallpaperLibraryWindow::Impl::CardRect(HWND grid, int index, bool widgets) const {
    const int columns = GridColumns(grid);
    const int col = index % columns;
    const int row = index / columns;
    const int scroll = widgets ? widgetScroll : wallpaperScroll;
    const int cardW = CardWidth(grid);
    const int cardH = CardHeight(grid);
    const int left = CardGap() + col * (cardW + CardGap());
    const int top = CardGap() + row * (cardH + CardGap()) - scroll;
    return RECT{left, top, left + cardW, top + cardH};
}

int WallpaperLibraryWindow::Impl::HitTest(HWND grid, POINT point, bool widgets) const {
    const int count = static_cast<int>(widgets ? visibleWidgets.size() : visibleWallpapers.size());
    for (int i = 0; i < count; ++i) {
        RECT rect = CardRect(grid, i, widgets);
        if (PtInRect(&rect, point)) return i;
    }
    return -1;
}

HBITMAP WallpaperLibraryWindow::Impl::LoadWallpaperPreviewBitmap(const fs::path& path) {
    if (path.empty()) return nullptr;
    std::error_code ec;
    const fs::path normalized = fs::weakly_canonical(path, ec);
    const fs::path source = ec ? path : normalized;
    if (!fs::is_regular_file(source, ec)) return nullptr;

    const std::wstring key = LowerCopy(source.wstring());
    if (const auto it = wallpaperPreviewBitmaps.find(key); it != wallpaperPreviewBitmaps.end())
        return it->second;

    if (!wallpaperPreviewWic) {
        if (FAILED(CoCreateInstance(
                CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(wallpaperPreviewWic.GetAddressOf()))))
            return nullptr;
    }

    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wallpaperPreviewWic->CreateDecoderFromFilename(
            source.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad,
            decoder.GetAddressOf())))
        return nullptr;

    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf()))) return nullptr;

    UINT width = 0;
    UINT height = 0;
    if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0) return nullptr;

    constexpr UINT kMaxDimension = 1200;
    const double scale = std::min(
        1.0,
        std::min(static_cast<double>(kMaxDimension) / width,
                 static_cast<double>(kMaxDimension) / height));
    const UINT targetW = std::max<UINT>(1, static_cast<UINT>(std::lround(width * scale)));
    const UINT targetH = std::max<UINT>(1, static_cast<UINT>(std::lround(height * scale)));

    IWICBitmapSource* bitmapSource = frame.Get();
    Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
    if (targetW != width || targetH != height) {
        if (FAILED(wallpaperPreviewWic->CreateBitmapScaler(scaler.GetAddressOf())) ||
            FAILED(scaler->Initialize(
                frame.Get(), targetW, targetH, WICBitmapInterpolationModeFant)))
            return nullptr;
        bitmapSource = scaler.Get();
    }

    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    if (FAILED(wallpaperPreviewWic->CreateFormatConverter(converter.GetAddressOf())) ||
        FAILED(converter->Initialize(
            bitmapSource, GUID_WICPixelFormat32bppBGR,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        return nullptr;

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(targetW);
    info.bmiHeader.biHeight = -static_cast<LONG>(targetH);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) {
        if (bitmap) DeleteObject(bitmap);
        return nullptr;
    }

    const UINT stride = targetW * 4;
    const UINT bytes = stride * targetH;
    if (FAILED(converter->CopyPixels(nullptr, stride, bytes, static_cast<BYTE*>(bits)))) {
        DeleteObject(bitmap);
        return nullptr;
    }

    wallpaperPreviewBitmaps.emplace(key, bitmap);
    return bitmap;
}

bool WallpaperLibraryWindow::Impl::DrawWallpaperBitmapCover(HDC dc, const RECT& rect, HBITMAP bitmap) const {
    if (!dc || !bitmap) return false;
    BITMAP source{};
    if (GetObjectW(bitmap, sizeof(source), &source) != sizeof(source) ||
        source.bmWidth <= 0 || source.bmHeight <= 0)
        return false;

    const int targetW = RectWidth(rect);
    const int targetH = RectHeight(rect);
    const double targetAspect = static_cast<double>(targetW) / targetH;
    const double sourceAspect = static_cast<double>(source.bmWidth) / source.bmHeight;

    int srcX = 0;
    int srcY = 0;
    int srcW = source.bmWidth;
    int srcH = source.bmHeight;
    if (sourceAspect > targetAspect) {
        srcW = std::max(1, static_cast<int>(std::lround(source.bmHeight * targetAspect)));
        srcX = (source.bmWidth - srcW) / 2;
    } else if (sourceAspect < targetAspect) {
        srcH = std::max(1, static_cast<int>(std::lround(source.bmWidth / targetAspect)));
        srcY = (source.bmHeight - srcH) / 2;
    }

    HDC memory = CreateCompatibleDC(dc);
    if (!memory) return false;
    HGDIOBJ oldBitmap = SelectObject(memory, bitmap);
    const int oldMode = SetStretchBltMode(dc, HALFTONE);
    const BOOL copied = StretchBlt(
        dc, rect.left, rect.top, targetW, targetH,
        memory, srcX, srcY, srcW, srcH, SRCCOPY);
    SetStretchBltMode(dc, oldMode);
    SelectObject(memory, oldBitmap);
    DeleteDC(memory);
    return copied != FALSE;
}

void WallpaperLibraryWindow::Impl::DrawWallpaperPreview(HDC dc, const RECT& rect, const WallpaperLibraryItem& item) {
    fs::path previewPath = item.thumbnail;
    if (previewPath.empty() && item.kind == LibraryWallpaperKind::Image)
        previewPath = item.source;
    if (!previewPath.empty()) {
        if (HBITMAP bitmap = LoadWallpaperPreviewBitmap(previewPath)) {
            if (DrawWallpaperBitmapCover(dc, rect, bitmap)) return;
        }
    }

    // Non-image packages without a preview retain a deterministic fallback card.
    COLORREF base = RGB(36, 42, 54);
    COLORREF accent = RGB(92, 135, 255);
    if (item.kind == LibraryWallpaperKind::Scene) {
        const std::wstring id = LowerCopy(item.id);
        if (ContainsAny(id, {L"whale-cloud", L"aurora"})) {
            base = RGB(39, 83, 160); accent = RGB(242, 169, 226);
        } else if (ContainsAny(id, {L"neon-city", L"neon"})) {
            base = RGB(18, 6, 32); accent = RGB(255, 96, 180);
        } else if (ContainsAny(id, {L"mystic-moon", L"moon"})) {
            base = RGB(25, 46, 90); accent = RGB(177, 196, 255);
        }
    } else if (item.kind == LibraryWallpaperKind::Web) {
        base = RGB(25, 46, 72); accent = RGB(76, 170, 235);
    } else if (item.kind == LibraryWallpaperKind::Video) {
        base = RGB(45, 34, 60); accent = RGB(181, 100, 235);
    } else if (item.kind == LibraryWallpaperKind::Image) {
        base = RGB(42, 58, 48); accent = RGB(99, 190, 132);
    }
    FillSolid(dc, rect, base);
    HPEN pen = CreatePen(PS_SOLID, 1, accent);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    const int step = std::max(S(28), 1);
    for (int x = rect.left; x < rect.right; x += step) {
        MoveToEx(dc, x, rect.top, nullptr);
        LineTo(dc, x, rect.bottom);
    }
    for (int y = rect.top; y < rect.bottom; y += step) {
        MoveToEx(dc, rect.left, y, nullptr);
        LineTo(dc, rect.right, y);
    }
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

void WallpaperLibraryWindow::Impl::DrawWallpaperCard(HDC dc, int index, const RECT& card) {
    if (index < 0 || static_cast<std::size_t>(index) >= visibleWallpapers.size()) return;
    const auto& item = visibleWallpapers[static_cast<std::size_t>(index)];
    const bool selected = _wcsicmp(item.id.c_str(), selectedWallpaperId.c_str()) == 0;
    const bool hover = wallpaperHover == index;

    RECT preview = card;
    preview.bottom -= S(50);
    DrawWallpaperPreview(dc, preview, item);

    RECT textRect{card.left, card.bottom - S(50), card.right, card.bottom};
    FillSolid(dc, textRect, RGB(250, 250, 252));
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ old = SelectObject(dc, cardTitleFont);
    SetTextColor(dc, RGB(30, 30, 34));
    RECT titleRect{card.left + S(9), card.bottom - S(45), card.right - S(34), card.bottom - S(24)};
    DrawTextW(dc, item.title.c_str(), -1, &titleRect, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_VCENTER);
    SelectObject(dc, cardSmallFont);
    SetTextColor(dc, RGB(105, 108, 118));
    std::wstring meta = DescriptionFor(item);
    if (SourceMissing(item)) meta += L" 路 涓嶅彲鐢?;
    RECT metaRect{card.left + S(9), card.bottom - S(24), card.right - S(8), card.bottom - S(5)};
    DrawTextW(dc, meta.c_str(), -1, &metaRect, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_VCENTER);
    if (item.favorite) {
        SelectObject(dc, cardTitleFont);
        SetTextColor(dc, RGB(230, 170, 24));
        RECT star{card.right - S(30), card.bottom - S(46), card.right - S(6), card.bottom - S(20)};
        DrawTextW(dc, L"鈽?, -1, &star, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    SelectObject(dc, old);

    FrameSolid(dc, card, selected ? GetSysColor(COLOR_HIGHLIGHT) : (hover ? RGB(155, 160, 170) : RGB(222, 224, 230)), selected ? 2 : 1);
}

bool WallpaperLibraryWindow::Impl::EnsureNativeWidgetPreviewRenderer() {
    if (!widgetPreviewFactory) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, widgetPreviewFactory.GetAddressOf()))) return false;
    }
    if (!widgetPreviewDWrite) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(widgetPreviewDWrite.GetAddressOf())))) return false;
    }
    if (!widgetPreviewTarget) {
        const auto properties = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            96.0f, 96.0f);
        if (FAILED(widgetPreviewFactory->CreateDCRenderTarget(&properties, widgetPreviewTarget.GetAddressOf()))) return false;
    }
    return true;
}

bool WallpaperLibraryWindow::Impl::DrawNativeWidgetPreview(HDC dc, const RECT& bounds, const DesktopWidget& widget,
                             NativeWidgetPreset preset) {
    if (!EnsureNativeWidgetPreviewRenderer()) return false;
    RECT render = bounds;
    InflateRect(&render, -S(6), -S(6));
    const int availableW = std::max(1, RectWidth(render));
    const int availableH = std::max(1, RectHeight(render));
    const float screenW = static_cast<float>(std::max(1, GetSystemMetrics(SM_CXSCREEN)));
    const float screenH = static_cast<float>(std::max(1, GetSystemMetrics(SM_CYSCREEN)));
    const float aspect = std::clamp((widget.width * screenW) / std::max(1.0f, widget.height * screenH), 0.35f, 4.0f);
    if (static_cast<float>(availableW) / availableH > aspect) {
        const int fittedW = std::max(1, static_cast<int>(std::lround(availableH * aspect)));
        render.left += (availableW - fittedW) / 2;
        render.right = render.left + fittedW;
    } else {
        const int fittedH = std::max(1, static_cast<int>(std::lround(availableW / aspect)));
        render.top += (availableH - fittedH) / 2;
        render.bottom = render.top + fittedH;
    }

    FillSolid(dc, bounds, RGB(248, 250, 253));
    if (FAILED(widgetPreviewTarget->BindDC(dc, &render))) return false;
    widgetPreviewTarget->SetDpi(96.0f, 96.0f);

    const UINT desktopDpi = std::max<UINT>(USER_DEFAULT_SCREEN_DPI, GetDpiForWindow(window));
    const float designW = std::max(1.0f, widget.width * screenW * USER_DEFAULT_SCREEN_DPI / static_cast<float>(desktopDpi));
    const float designH = std::max(1.0f, widget.height * screenH * USER_DEFAULT_SCREEN_DPI / static_cast<float>(desktopDpi));
    const float scaleX = static_cast<float>(std::max(1, RectWidth(render))) / designW;
    const float scaleY = static_cast<float>(std::max(1, RectHeight(render))) / designH;
    const float scale = std::max(0.01f, std::min(scaleX, scaleY));

    NativeWidgetPaintContext context{};
    context.target = widgetPreviewTarget.Get();
    context.dwrite = widgetPreviewDWrite.Get();
    context.width = designW;
    context.height = designH;
    context.clearBackground = false;
    // 蹇呴』娲诲埌 PaintNativeWidgetPreset 璋冪敤涔嬪悗:context.weather 鏄€熺敤鎸囬拡銆?
    NativeWeatherSnapshot previewWeather;
    if (preset == NativeWidgetPreset::WeatherGlass) {
        // CAP-05:棰勮涓庢闈㈠崱鐗囧悓婧?鈥斺€?鍚屼竴浠藉叚鎬佸揩鐓с€佸悓涓€鏉?Judge 鍒ゆ嵁銆?
        // 棰勮鑻ヨ嚜宸卞彧鐪?valid,灏变細鍑虹幇"棰勮鏄剧ず 23掳銆佹闈㈠崱鐗囨樉绀哄凡杩囨湡"銆?
        const auto weatherProvider =
            desktop::BuildWeatherProviderSnapshot(widgetWeather, static_cast<std::int64_t>(desktop::NowUnixMsForPresentation()));
        context.weather = &widgetWeather;
        const auto verdict = desktop::JudgeProviderSnapshot(
            weatherProvider, desktop::NowUnixMsForPresentation());
        if (!verdict.usable) {
            previewWeather = widgetWeather;
            previewWeather.valid = false;
            previewWeather.status =
                weatherProvider.observedAtUnixMs == 0 && !weatherProvider.statusText.empty()
                    ? weatherProvider.statusText
                    : verdict.reason;
            context.weather = &previewWeather;
        }
    }
    if (preset == NativeWidgetPreset::GlassClock) {
        GetLocalTime(&context.localTime);
        context.hasTime = true;
    }
    if (preset == NativeWidgetPreset::TodayTasks) {
        // D-2/CAP-05:棰勮涓庢闈㈠崱鐗囨秷璐瑰悓涓€浠?ProviderSnapshot(鍚屼竴涓?
        // CaptureProviderSnapshot 鈫?BuildTodayTaskCardModel 璺緞)銆傞瑙堢湅涓嶅埌
        // 鍗＄墖鏄剧ず涓嶅嚭鏉ョ殑鐘舵€?涔熶笉浼氳嚜宸辩紪涓€涓姸鎬併€?
        desktop::ProviderSnapshot previewSnapshot;
        std::wstring previewTaskError;
        desktop::TodayTaskContentProvider::CaptureProviderSnapshot(&previewSnapshot, &previewTaskError);
        previewTaskModel = desktop::BuildTodayTaskCardModel(
            previewSnapshot, kPreviewTaskRows, desktop::NowUnixMsForPresentation());
        context.tasks = &previewTaskModel;
    }
    widgetPreviewTarget->BeginDraw();
    widgetPreviewTarget->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale));
    PaintNativeWidgetPreset(context, preset);
    widgetPreviewTarget->SetTransform(D2D1::Matrix3x2F::Identity());
    return SUCCEEDED(widgetPreviewTarget->EndDraw());
}

void WallpaperLibraryWindow::Impl::DrawWidgetCard(HDC dc, int index, const RECT& card) {
    if (index < 0 || static_cast<std::size_t>(index) >= visibleWidgets.size()) return;
    const auto& widget = visibleWidgets[static_cast<std::size_t>(index)];
    const bool selected = _wcsicmp(widget.id.c_str(), selectedWidgetId.c_str()) == 0;
    const bool hover = widgetHover == index;
    const auto* health = HealthFor(widget.id);

    RECT preview = card;
    preview.bottom -= S(50);
    bool exactPreview = false;
    if (widget.kind == DesktopWidgetKind::Content) {
        std::wstring ignored;
        exactPreview = widgetContentPreview.Draw(dc, preview, widget, widgetController, &ignored);
    } else if (widget.kind == DesktopWidgetKind::Native) {
        NativeWidgetPreset nativePreset{};
        exactPreview = ParseNativePreset(widget.source.wstring(), &nativePreset) &&
                       DrawNativeWidgetPreview(dc, preview, widget, nativePreset);
    }
    if (!exactPreview) {
        FillSolid(dc, preview, RGB(72, 87, 132));
        SetBkMode(dc, TRANSPARENT);
        HGDIOBJ previewOld = SelectObject(dc, titleFont);
        SetTextColor(dc, RGB(250, 252, 255));
        DrawTextW(dc, L"缁勪欢", -1, &preview, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, previewOld);
    }

    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ old = SelectObject(dc, titleFont);

    RECT textRect{card.left, card.bottom - S(50), card.right, card.bottom};
    FillSolid(dc, textRect, RGB(250, 250, 252));
    SelectObject(dc, cardTitleFont);
    SetTextColor(dc, RGB(30, 30, 34));
    RECT titleRect{card.left + S(9), card.bottom - S(45), card.right - S(8), card.bottom - S(24)};
    DrawTextW(dc, widget.title.c_str(), -1, &titleRect, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_VCENTER);
    SelectObject(dc, cardSmallFont);
    const bool healthy = health && health->renderingHealthy;
    SetTextColor(dc, healthy ? RGB(28, 145, 78) : (widget.enabled ? RGB(205, 115, 40) : RGB(120, 124, 134)));
    std::wstring meta;
    desktop::UiRegionPresentation region;
    const bool hasRegion = widget.enabled && WidgetRegionFor(widget, &region);
    if (!widget.enabled) meta = L"鈼?宸插仠鐢?;
    // UX-05:鏁版嵁鍨嬬粍浠剁殑绌?鍔犺浇/閿欒/绂荤嚎/鎾ら攢浼樺厛浜庡仴搴烽仴娴?鈥斺€?
    // 鍗＄墖涓?杩愯姝ｅ父"鑰屽唴瀹瑰叾瀹炴槸"璇讳笉鍒?鏄渶璇浜虹殑涓€绉嶇粍鍚堛€?
    else if (hasRegion) meta = L"鈼?" + region.title;
    else if (healthy) meta = L"鈼?杩愯姝ｅ父";
    else if (health && !health->detail.empty()) meta = L"鈼?" + health->detail;
    else meta = L"鈼?绛夊緟妗岄潰杩愯鏃?;
    meta += L" 路 " + FriendlyMonitor(widget.monitorId);
    RECT metaRect{card.left + S(9), card.bottom - S(24), card.right - S(8), card.bottom - S(5)};
    DrawTextW(dc, meta.c_str(), -1, &metaRect, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_VCENTER);
    SelectObject(dc, old);

    FrameSolid(dc, card, selected ? GetSysColor(COLOR_HIGHLIGHT) : (hover ? RGB(155, 160, 170) : RGB(222, 224, 230)), selected ? 2 : 1);
}

void WallpaperLibraryWindow::Impl::PaintGrid(HWND grid, bool widgets) {
    PAINTSTRUCT ps{};
    HDC paintDc = BeginPaint(grid, &ps);
    RECT client{};
    GetClientRect(grid, &client);
    const int width = std::max(1, RectWidth(client));
    const int height = std::max(1, RectHeight(client));
    HDC bufferDc = CreateCompatibleDC(paintDc);
    HBITMAP bufferBitmap = bufferDc ? CreateCompatibleBitmap(paintDc, width, height) : nullptr;
    HGDIOBJ oldBitmap = bufferBitmap ? SelectObject(bufferDc, bufferBitmap) : nullptr;
    HDC dc = bufferBitmap ? bufferDc : paintDc;

    FillSolid(dc, client, RGB(255, 255, 255));
    const int count = static_cast<int>(widgets ? visibleWidgets.size() : visibleWallpapers.size());
    for (int i = 0; i < count; ++i) {
        RECT card = CardRect(grid, i, widgets);
        RECT clipped{};
        if (!IntersectRect(&clipped, &card, &client)) continue;
        if (widgets) DrawWidgetCard(dc, i, card);
        else DrawWallpaperCard(dc, i, card);
    }
    if (count == 0) {
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(115, 118, 128));
        HGDIOBJ old = SelectObject(dc, bodyFont);
        // An empty grid meant one of two things, and this used to claim the worse one
        // for both: "妗岄潰搴撲负绌? is false whenever the library has wallpapers and only
        // the search or the chip row matched none of them -- which sends the user off
        // to import files they already have. With a 鏀惰棌 chip the empty case is the
        // first thing a new user sees (nothing is favorited yet), so the distinction
        // stopped being pedantic.
        std::wstring empty;
        if (widgets) {
            empty = L"杩樻病鏈夊皬缁勪欢銆傜偣鍙充笅瑙掋€屾柊寤烘闈㈠皬缁勪欢銆嶉€夋嫨绫诲瀷銆?;
        } else if (!library || library->Items().empty()) {
            empty = L"妗岄潰搴撲负绌恒€備娇鐢ㄥ彸涓婅鈥滄坊鍔犫€濆鍏ュ绾搞€?;
        } else if (WindowText(search).empty()) {
            empty = wallpaperFilterIndex > 0
                ? L"褰撳墠绛涢€変笅娌℃湁澹佺焊銆傜偣銆屽叏閮ㄣ€嶆煡鐪嬪簱閲岀殑鎵€鏈夊绾搞€?
                : L"娌℃湁鍙樉绀虹殑澹佺焊銆?;
        } else {
            empty = L"娌℃湁鍖归厤銆? + WindowText(search) + L"銆嶇殑澹佺焊銆傛崲涓叧閿瘝锛屾垨娓呯┖鎼滅储銆?;
        }
        DrawTextW(dc, empty.c_str(), -1, &client, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, old);
    }
    if (bufferBitmap) BitBlt(paintDc, 0, 0, width, height, bufferDc, 0, 0, SRCCOPY);
    if (oldBitmap) SelectObject(bufferDc, oldBitmap);
    if (bufferBitmap) DeleteObject(bufferBitmap);
    if (bufferDc) DeleteDC(bufferDc);
    EndPaint(grid, &ps);
}

void WallpaperLibraryWindow::Impl::ScrollGrid(HWND grid, bool widgets, int delta) {
    int& offset = GridScrollRef(widgets);
    RECT rc{};
    GetClientRect(grid, &rc);
    const int maxOffset = std::max(0, GridContentHeight(grid, widgets) - RectHeight(rc));
    offset = std::clamp(offset + delta, 0, maxOffset);
    UpdateGridScroll(grid, widgets);
    InvalidateRect(grid, nullptr, TRUE);
}

LRESULT WallpaperLibraryWindow::Impl::DrawPrimaryButton(const DRAWITEMSTRUCT* draw) const {
    if (!draw) return FALSE;
    const bool enabled = IsWindowEnabled(draw->hwndItem) != FALSE;
    const bool pressed = (draw->itemState & ODS_SELECTED) != 0;
    const COLORREF fillColor = !enabled
        ? RGB(184, 201, 224)
        : pressed ? RGB(25, 93, 205) : RGB(37, 116, 236);
    const COLORREF borderColor = !enabled
        ? RGB(170, 188, 214)
        : pressed ? RGB(20, 78, 176) : RGB(31, 101, 214);

    HBRUSH fill = CreateSolidBrush(fillColor);
    HPEN pen = CreatePen(PS_SOLID, 1, borderColor);
    HGDIOBJ oldBrush = SelectObject(draw->hDC, fill);
    HGDIOBJ oldPen = SelectObject(draw->hDC, pen);
    const int radius = S(12);
    RoundRect(draw->hDC, draw->rcItem.left, draw->rcItem.top,
              draw->rcItem.right, draw->rcItem.bottom, radius, radius);
    SelectObject(draw->hDC, oldPen);
    SelectObject(draw->hDC, oldBrush);
    DeleteObject(pen);
    DeleteObject(fill);

    wchar_t text[96]{};
    GetWindowTextW(draw->hwndItem, text, static_cast<int>(std::size(text)));
    SetBkMode(draw->hDC, TRANSPARENT);
    SetTextColor(draw->hDC, RGB(255, 255, 255));
    HGDIOBJ oldFont = SelectObject(draw->hDC, cardTitleFont ? cardTitleFont : bodyFont);
    RECT label = draw->rcItem;
    DrawTextW(draw->hDC, text, -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(draw->hDC, oldFont);
    if (draw->itemState & ODS_FOCUS) {
        RECT focus = draw->rcItem;
        InflateRect(&focus, -S(4), -S(4));
        DrawFocusRect(draw->hDC, &focus);
    }
    return TRUE;
}

LRESULT WallpaperLibraryWindow::Impl::DrawNavButton(const DRAWITEMSTRUCT* draw) {
    if (!draw) return FALSE;
    const bool active = static_cast<int>(draw->CtlID) == activeNavId;
    const COLORREF background = active ? RGB(229, 241, 255) : RGB(241, 247, 255);
    FillSolid(draw->hDC, draw->rcItem, background);
    SetBkMode(draw->hDC, TRANSPARENT);
    SetTextColor(draw->hDC, active ? RGB(35, 105, 225) : RGB(45, 65, 98));
    HGDIOBJ old = SelectObject(draw->hDC, active ? cardTitleFont : bodyFont);
    wchar_t text[64]{};
    GetWindowTextW(draw->hwndItem, text, static_cast<int>(std::size(text)));
    RECT label = draw->rcItem;
    label.left += S(14);
    DrawTextW(draw->hDC, text, -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if (active) {
        RECT line{draw->rcItem.left, draw->rcItem.top + S(7), draw->rcItem.left + S(3), draw->rcItem.bottom - S(7)};
        FillSolid(draw->hDC, line, GetSysColor(COLOR_HIGHLIGHT));
    }
    if (draw->itemState & ODS_FOCUS) DrawFocusRect(draw->hDC, &draw->rcItem);
    SelectObject(draw->hDC, old);
    return TRUE;
}

LRESULT WallpaperLibraryWindow::Impl::DrawContentFilterButton(const DRAWITEMSTRUCT* draw) {
    if (!draw) return FALSE;
    const int controlId = static_cast<int>(draw->CtlID);
    const bool wallpaper = controlId >= kWallpaperFilterBaseId &&
                           controlId < kWallpaperFilterBaseId + kWallpaperFilterCount;
    const int index = wallpaper
        ? controlId - kWallpaperFilterBaseId
        : controlId - kWidgetFilterBaseId;
    const bool active = wallpaper ? index == wallpaperFilterIndex : index == widgetFilterIndex;

    HBRUSH fill = CreateSolidBrush(active ? RGB(37, 116, 236) : RGB(245, 248, 252));
    HPEN pen = CreatePen(PS_SOLID, 1, active ? RGB(37, 116, 236) : RGB(224, 231, 240));
    HGDIOBJ oldBrush = SelectObject(draw->hDC, fill);
    HGDIOBJ oldPen = SelectObject(draw->hDC, pen);
    const int radius = S(14);
    RoundRect(draw->hDC, draw->rcItem.left, draw->rcItem.top,
              draw->rcItem.right, draw->rcItem.bottom, radius, radius);
    SelectObject(draw->hDC, oldPen);
    SelectObject(draw->hDC, oldBrush);
    DeleteObject(pen);
    DeleteObject(fill);

    SetBkMode(draw->hDC, TRANSPARENT);
    SetTextColor(draw->hDC, active ? RGB(255, 255, 255) : RGB(55, 63, 78));
    HGDIOBJ oldFont = SelectObject(draw->hDC, active ? cardTitleFont : smallFont);
    wchar_t text[32]{};
    GetWindowTextW(draw->hwndItem, text, static_cast<int>(std::size(text)));
    RECT label = draw->rcItem;
    DrawTextW(draw->hDC, text, -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(draw->hDC, oldFont);
    if (draw->itemState & ODS_FOCUS) DrawFocusRect(draw->hDC, &draw->rcItem);
    return TRUE;
}

LRESULT CALLBACK WallpaperLibraryWindow::Impl::GridProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<Impl*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);
    const bool widgets = GetDlgCtrlID(hwnd) == kWidgetGridId;
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: self->PaintGrid(hwnd, widgets); return 0;
    case WM_SIZE: self->UpdateGridScroll(hwnd, widgets); InvalidateRect(hwnd, nullptr, FALSE); return 0;
    case WM_MOUSEWHEEL: self->ScrollGrid(hwnd, widgets, -GET_WHEEL_DELTA_WPARAM(wParam) / WHEEL_DELTA * self->S(72)); return 0;
    case WM_VSCROLL: {
        SCROLLINFO info{};
        info.cbSize = sizeof(info);
        info.fMask = SIF_ALL;
        GetScrollInfo(hwnd, SB_VERT, &info);
        int target = info.nPos;
        switch (LOWORD(wParam)) {
        case SB_LINEUP: target -= self->S(36); break;
        case SB_LINEDOWN: target += self->S(36); break;
        case SB_PAGEUP: target -= static_cast<int>(info.nPage); break;
        case SB_PAGEDOWN: target += static_cast<int>(info.nPage); break;
        case SB_THUMBTRACK: target = info.nTrackPos; break;
        default: break;
        }
        self->ScrollGrid(hwnd, widgets, target - self->GridScrollRef(widgets));
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int hit = self->HitTest(hwnd, pt, widgets);
        int& hover = self->GridHoverRef(widgets);
        if (hover != hit) { hover = hit; InvalidateRect(hwnd, nullptr, FALSE); }
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        self->GridHoverRef(widgets) = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int hit = self->HitTest(hwnd, pt, widgets);
        if (hit >= 0) {
            if (widgets) self->selectedWidgetId = self->visibleWidgets[static_cast<std::size_t>(hit)].id;
            else self->selectedWallpaperId = self->visibleWallpapers[static_cast<std::size_t>(hit)].id;
            self->UpdateFooter();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int hit = self->HitTest(hwnd, pt, widgets);
        if (hit < 0) return 0;
        if (widgets) {
            self->selectedWidgetId = self->visibleWidgets[static_cast<std::size_t>(hit)].id;
            self->UpdateFooter();
            self->ConfigureWidget();
        } else {
            self->selectedWallpaperId = self->visibleWallpapers[static_cast<std::size_t>(hit)].id;
            // Same as the widget branch right above, and for the same reason: the
            // second click of a double-click can land on a different card than the
            // first, and the single-click handler refreshed the footer for THAT one.
            // Without this, the footer keeps naming the previous wallpaper and keeps
            // its button states -- and the user is looking at a different row.
            self->UpdateFooter();
            self->ApplySelected();
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int hit = self->HitTest(hwnd, pt, widgets);
        if (hit < 0) return 0;
        if (widgets) {
            self->selectedWidgetId = self->visibleWidgets[static_cast<std::size_t>(hit)].id;
            self->UpdateFooter();
            POINT screen = pt;
            ClientToScreen(hwnd, &screen);
            self->ShowWidgetContextMenu(screen);
        } else {
            self->selectedWallpaperId = self->visibleWallpapers[static_cast<std::size_t>(hit)].id;
            self->UpdateFooter();
            POINT screen = pt;
            ClientToScreen(hwnd, &screen);
            self->ShowWallpaperContextMenu(screen);
        }
        return 0;
    }
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace whaledesk::wallpaper
