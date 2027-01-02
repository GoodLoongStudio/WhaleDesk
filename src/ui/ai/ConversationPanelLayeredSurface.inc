namespace whaledesk {
namespace {

struct ConversationLayerSurface {
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> target;
    HDC dc{};
    HBITMAP bitmap{};
    HGDIOBJ oldBitmap{};
    void* bits{};
    UINT width{};
    UINT height{};
    RECT attachRect{};
    RECT micRect{};
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> userAvatarBitmap;
    Microsoft::WRL::ComPtr<ID2D1Bitmap> aiAvatarBitmap;
    std::wstring userAvatarKey;
    std::wstring aiAvatarKey;
    // Backing bytes for the in-memory WIC streams. ID2D1RenderTarget keeps the WIC
    // source alive for the lifetime of the bitmap, so these must outlive the bitmaps.
    std::vector<BYTE> userAvatarBytes;
    std::vector<BYTE> aiAvatarBytes;
};

ConversationLayerSurface gConversationSurface;

void ReleaseConversationLayerSurface() {
    auto& s = gConversationSurface;
    s.userAvatarBitmap.Reset();
    s.aiAvatarBitmap.Reset();
    s.target.Reset();
    s.dwrite.Reset();
    s.d2d.Reset();
    if (s.dc && s.oldBitmap) SelectObject(s.dc, s.oldBitmap);
    if (s.bitmap) DeleteObject(s.bitmap);
    if (s.dc) DeleteDC(s.dc);
    s = {};
}

bool EnsureConversationLayerSurface(UINT width, UINT height) {
    auto& s = gConversationSurface;
    if (!width || !height) return false;
    if (!s.d2d && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, s.d2d.GetAddressOf()))) return false;
    if (!s.dwrite && FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(s.dwrite.GetAddressOf())))) return false;

    if (s.target && s.dc && s.bitmap && s.bits && s.width == width && s.height == height) {
        RECT bind{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
        return SUCCEEDED(s.target->BindDC(s.dc, &bind));
    }

    s.target.Reset();
    if (s.dc && s.oldBitmap) { SelectObject(s.dc, s.oldBitmap); s.oldBitmap = nullptr; }
    if (s.bitmap) { DeleteObject(s.bitmap); s.bitmap = nullptr; }
    if (s.dc) { DeleteDC(s.dc); s.dc = nullptr; }
    s.bits = nullptr;

    s.dc = CreateCompatibleDC(nullptr);
    if (!s.dc) return false;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(width);
    info.bmiHeader.biHeight = -static_cast<LONG>(height);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    s.bitmap = CreateDIBSection(s.dc, &info, DIB_RGB_COLORS, &s.bits, nullptr, 0);
    if (!s.bitmap || !s.bits) { ReleaseConversationLayerSurface(); return false; }
    s.oldBitmap = SelectObject(s.dc, s.bitmap);
    if (!s.oldBitmap || s.oldBitmap == HGDI_ERROR) { s.oldBitmap = nullptr; ReleaseConversationLayerSurface(); return false; }

    const auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
    if (FAILED(s.d2d->CreateDCRenderTarget(&props, s.target.GetAddressOf()))) {
        ReleaseConversationLayerSurface();
        return false;
    }
    RECT bind{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    if (FAILED(s.target->BindDC(s.dc, &bind))) { ReleaseConversationLayerSurface(); return false; }
    s.width = width;
    s.height = height;
    return true;
}

Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> LayerBrush(ID2D1RenderTarget* target, UINT32 rgb, float alpha = 1.0f) {
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    target->CreateSolidColorBrush(D2D1::ColorF(rgb, alpha), brush.GetAddressOf());
    return brush;
}

Microsoft::WRL::ComPtr<IDWriteTextFormat> LayerFormat(
    float size, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
    DWRITE_TEXT_ALIGNMENT alignment = DWRITE_TEXT_ALIGNMENT_LEADING) {
    Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
    if (!gConversationSurface.dwrite) return format;
    gConversationSurface.dwrite->CreateTextFormat(
        L"Segoe UI Variable Text", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", format.GetAddressOf());
    if (!format) {
        gConversationSurface.dwrite->CreateTextFormat(
            L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", format.GetAddressOf());
    }
    if (format) {
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        format->SetTextAlignment(alignment);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
    return format;
}

Microsoft::WRL::ComPtr<IDWriteTextLayout> LayerLayout(
    const std::wstring& raw, IDWriteTextFormat* format, float width, float height = 4096.0f) {
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (!format || !gConversationSurface.dwrite) return layout;
    const std::wstring text = CleanMarkdown(raw.empty() ? L" " : raw);
    gConversationSurface.dwrite->CreateTextLayout(
        text.c_str(), static_cast<UINT32>(text.size()), format,
        std::max(1.0f, width), std::max(1.0f, height), layout.GetAddressOf());
    return layout;
}

void LayerText(ID2D1RenderTarget* target, const std::wstring& text, IDWriteTextFormat* format,
               ID2D1Brush* brush, float x, float y, float width, float height = 4096.0f) {
    auto layout = LayerLayout(text, format, width, height);
    if (layout) target->DrawTextLayout(D2D1::Point2F(x, y), layout.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

float LayerTextWidth(const std::wstring& text, IDWriteTextFormat* format, float maxWidth) {
    auto layout = LayerLayout(text, format, maxWidth);
    if (!layout) return maxWidth;
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics))) return maxWidth;
    return std::min(maxWidth, std::max(1.0f, metrics.widthIncludingTrailingWhitespace));
}

Microsoft::WRL::ComPtr<IDWriteTextLayout> LayerRawLayout(
    const std::wstring& text, IDWriteTextFormat* format, float width, float height = 4096.0f) {
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (!format || !gConversationSurface.dwrite) return layout;
    const wchar_t* content = text.empty() ? L" " : text.c_str();
    const UINT32 length = text.empty() ? 1u : static_cast<UINT32>(text.size());
    gConversationSurface.dwrite->CreateTextLayout(
        content, length, format, std::max(1.0f, width), std::max(1.0f, height),
        layout.GetAddressOf());
    return layout;
}

// Single-line input text and the placeholder are vertically centered in the input row
// so they line up with the send button instead of hugging the divider above.
float ConversationInputTextVerticalOffset(const std::wstring& text, IDWriteTextFormat* format,
                                          float width, float rowHeight) {
    if (text.empty() || !format) return 0.0f;
    auto layout = LayerRawLayout(text, format, width, 4096.0f);
    if (!layout) return 0.0f;
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics))) return 0.0f;
    if (metrics.height <= 0.0f || metrics.height >= rowHeight) return 0.0f;
    // Only center a compact single-line row; a tall (dragged) input box keeps text
    // top-aligned like a normal multiline editor.
    if (rowHeight > metrics.height * 2.0f) return 0.0f;
    return (rowHeight - metrics.height) * 0.5f;
}

Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> LayerGradient(
    ID2D1RenderTarget* target, D2D1_POINT_2F start, D2D1_POINT_2F end,
    UINT32 color0, float alpha0, UINT32 color1, float alpha1) {
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> stops;
    const D2D1_GRADIENT_STOP data[2] = {
        {0.0f, D2D1::ColorF(color0, alpha0)},
        {1.0f, D2D1::ColorF(color1, alpha1)}
    };
    if (FAILED(target->CreateGradientStopCollection(data, 2, stops.GetAddressOf())) || !stops) return {};
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> brush;
    target->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(start, end), stops.Get(), brush.GetAddressOf());
    return brush;
}

std::wstring LayerAvatarFileStamp(const std::wstring& path) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) return {};
    const auto modified = fs::last_write_time(path, ec);
    const long long ticks = ec ? 0 : static_cast<long long>(modified.time_since_epoch().count());
    return path + L"|" + std::to_wstring(size) + L"|" + std::to_wstring(ticks);
}

std::wstring ConversationAiDefaultAvatarPath() {
    const fs::path root = whaledesk::paths::ExecutableDirectory();
    if (root.empty()) return {};
    std::error_code ec;
    const fs::path png = root / L"Assets" / L"WhaleWhale.png";
    if (fs::is_regular_file(png, ec)) return png.wstring();
    const fs::path ico = root / L"Assets" / L"WhaleWhale.ico";
    if (fs::is_regular_file(ico, ec)) return ico.wstring();
    return {};
}

Microsoft::WRL::ComPtr<ID2D1Bitmap> LayerLoadAvatarBitmap(
    ID2D1RenderTarget* target, const std::wstring& path, std::vector<BYTE>* keepAlive) {
    Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    if (!target || path.empty() || !keepAlive) return bitmap;
    auto& s = gConversationSurface;
    if (!s.wic) {
        CoCreateInstance(
            CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(s.wic.GetAddressOf()));
    }
    if (!s.wic) return bitmap;
    // Read the file into memory first: decoding straight from the filename leaves the
    // file locked for as long as the Direct2D bitmap keeps its WIC source alive, which
    // would block replacing or deleting an avatar the user just picked.
    std::ifstream file(fs::path(path), std::ios::binary);
    if (!file) return bitmap;
    keepAlive->assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    if (keepAlive->empty() || keepAlive->size() > 64u * 1024u * 1024u) {
        keepAlive->clear();
        return bitmap;
    }
    Microsoft::WRL::ComPtr<IWICStream> stream;
    if (FAILED(s.wic->CreateStream(stream.GetAddressOf())) || !stream) return bitmap;
    if (FAILED(stream->InitializeFromMemory(
            keepAlive->data(), static_cast<DWORD>(keepAlive->size())))) return bitmap;
    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(s.wic->CreateDecoderFromStream(
            stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad,
            decoder.GetAddressOf())) || !decoder) return bitmap;
    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf())) || !frame) return bitmap;
    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    if (FAILED(s.wic->CreateFormatConverter(converter.GetAddressOf())) || !converter) return bitmap;
    if (FAILED(converter->Initialize(
            frame.Get(), GUID_WICPixelFormat32bppPBGRA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) return bitmap;
    if (FAILED(target->CreateBitmapFromWicBitmap(converter.Get(), nullptr, bitmap.GetAddressOf()))) return {};
    return bitmap;
}

ID2D1Bitmap* LayerResolveAvatarBitmap(ID2D1RenderTarget* target, bool user) {
    auto& s = gConversationSurface;
    std::wstring path = FindConversationAvatarFile(user);
    if (path.empty() && !user) path = ConversationAiDefaultAvatarPath();
    auto& cached = user ? s.userAvatarBitmap : s.aiAvatarBitmap;
    auto& key = user ? s.userAvatarKey : s.aiAvatarKey;
    auto& bytes = user ? s.userAvatarBytes : s.aiAvatarBytes;
    if (path.empty()) {
        cached.Reset();
        key.clear();
        bytes.clear();
        return nullptr;
    }
    const std::wstring stamp = LayerAvatarFileStamp(path);
    if (cached && key == stamp) return cached.Get();
    cached.Reset();
    bytes.clear();
    cached = LayerLoadAvatarBitmap(target, path, &bytes);
    key = cached ? stamp : std::wstring{};
    return cached.Get();
}

void LayerAvatarImage(ID2D1RenderTarget* target, ID2D1Bitmap* bitmap,
                      float cx, float cy, float radius, bool dark) {
    auto ring = LayerBrush(target, dark ? 0x2A3547 : 0xFFFFFF, 0.98f);
    target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius + 1.5f, radius + 1.5f), ring.Get());
    Microsoft::WRL::ComPtr<ID2D1EllipseGeometry> clip;
    Microsoft::WRL::ComPtr<ID2D1Layer> layerResource;
    const bool hasClip = gConversationSurface.d2d &&
        SUCCEEDED(gConversationSurface.d2d->CreateEllipseGeometry(
            D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), clip.GetAddressOf())) && clip &&
        SUCCEEDED(target->CreateLayer(nullptr, layerResource.GetAddressOf())) && layerResource;
    if (hasClip) {
        D2D1_LAYER_PARAMETERS layer{};
        layer.contentBounds = D2D1::RectF(cx - radius - 1.0f, cy - radius - 1.0f,
                                          cx + radius + 1.0f, cy + radius + 1.0f);
        layer.geometricMask = clip.Get();
        layer.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
        layer.maskTransform = D2D1::Matrix3x2F::Identity();
        layer.opacity = 1.0f;
        layer.layerOptions = D2D1_LAYER_OPTIONS_NONE;
        target->PushLayer(layer, layerResource.Get());
    }
    const D2D1_SIZE_F size = bitmap->GetSize();
    const float side = std::min(size.width, size.height);
    const D2D1_RECT_F source = D2D1::RectF(
        (size.width - side) * 0.5f, (size.height - side) * 0.5f,
        (size.width + side) * 0.5f, (size.height + side) * 0.5f);
    const D2D1_RECT_F destination = D2D1::RectF(cx - radius, cy - radius, cx + radius, cy + radius);
    target->DrawBitmap(bitmap, &destination, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &source);
    if (hasClip) target->PopLayer();
    auto outline = LayerBrush(target, dark ? 0x3A4658 : 0xE2E9F2, 0.96f);
    target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius - 0.5f, radius - 0.5f), outline.Get(), 1.0f);
}

void LayerAvatar(ID2D1RenderTarget* target, float cx, float cy, float radius, bool user, bool dark) {
    auto ring = LayerBrush(target, dark ? 0x2A3547 : 0xFFFFFF, 0.96f);
    target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius + 1.5f, radius + 1.5f), ring.Get());
    auto fill = user
        ? LayerGradient(target, D2D1::Point2F(cx - radius, cy - radius), D2D1::Point2F(cx + radius, cy + radius), 0xFFC58B, 0.98f, 0xFF8A65, 0.98f)
        : LayerGradient(target, D2D1::Point2F(cx - radius, cy - radius), D2D1::Point2F(cx + radius, cy + radius), 0x5CA8FF, 0.98f, 0x7B6BFF, 0.98f);
    if (fill) {
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), fill.Get());
    } else {
        auto fallback = LayerBrush(target, user ? 0xFFA06B : 0x5B8CFF, 0.98f);
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), fallback.Get());
    }
    auto white = LayerBrush(target, 0xFFFFFF, 0.97f);
    if (user) {
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - radius * 0.18f), radius * 0.26f, radius * 0.26f), white.Get());
        target->FillRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(cx - radius * 0.42f, cy + radius * 0.12f, cx + radius * 0.42f, cy + radius * 0.86f),
            radius * 0.42f, radius * 0.42f), white.Get());
    } else {
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - radius * 0.12f, cy + radius * 0.06f), radius * 0.50f, radius * 0.34f), white.Get());
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> tail;
        if (gConversationSurface.d2d &&
            SUCCEEDED(gConversationSurface.d2d->CreatePathGeometry(tail.GetAddressOf())) && tail) {
            Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(tail->Open(sink.GetAddressOf())) && sink) {
                sink->BeginFigure(D2D1::Point2F(cx + radius * 0.20f, cy - radius * 0.02f), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(cx + radius * 0.62f, cy - radius * 0.30f));
                sink->AddLine(D2D1::Point2F(cx + radius * 0.56f, cy + radius * 0.14f));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                target->FillGeometry(tail.Get(), white.Get());
            }
        }
        auto eye = LayerBrush(target, dark ? 0x1E3A8A : 0x2B5BFF, 0.95f);
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - radius * 0.30f, cy - radius * 0.02f), radius * 0.07f, radius * 0.07f), eye.Get());
    }
}

void LayerAvatarCustom(ID2D1RenderTarget* target, float cx, float cy, float radius, bool user, bool dark) {
    if (ID2D1Bitmap* bitmap = LayerResolveAvatarBitmap(target, user)) {
        LayerAvatarImage(target, bitmap, cx, cy, radius, dark);
        return;
    }
    LayerAvatar(target, cx, cy, radius, user, dark);
}

void LayerPaperclip(ID2D1RenderTarget* target, ID2D1Brush* brush, float x, float y) {
    target->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x - 5.0f, y - 10.0f, x + 5.0f, y + 10.0f), 5.0f, 5.0f), brush, 1.35f);
    target->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x - 1.5f, y - 7.0f, x + 2.5f, y + 6.0f), 2.0f, 2.0f), brush, 1.1f);
}

void LayerMic(ID2D1RenderTarget* target, ID2D1Brush* brush, float x, float y) {
    target->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x - 3.7f, y - 9.0f, x + 3.7f, y + 4.0f), 3.7f, 3.7f), brush, 1.35f);
    target->DrawLine(D2D1::Point2F(x - 7.0f, y + 1.0f), D2D1::Point2F(x - 5.0f, y + 7.0f), brush, 1.35f);
    target->DrawLine(D2D1::Point2F(x + 7.0f, y + 1.0f), D2D1::Point2F(x + 5.0f, y + 7.0f), brush, 1.35f);
    target->DrawLine(D2D1::Point2F(x - 5.0f, y + 7.0f), D2D1::Point2F(x + 5.0f, y + 7.0f), brush, 1.35f);
    target->DrawLine(D2D1::Point2F(x, y + 7.0f), D2D1::Point2F(x, y + 13.0f), brush, 1.35f);
    target->DrawLine(D2D1::Point2F(x - 4.0f, y + 13.0f), D2D1::Point2F(x + 4.0f, y + 13.0f), brush, 1.35f);
}

enum class HeaderGlyphKind { Search, Pin, History, More, Close };

void LayerHeaderIcon(ID2D1RenderTarget* target, ID2D1Brush* brush, const RECT& rect,
                     HeaderGlyphKind glyph, bool active = false, bool dark = false) {
    const float left = static_cast<float>(rect.left), top = static_cast<float>(rect.top);
    const float right = static_cast<float>(rect.right), bottom = static_cast<float>(rect.bottom);
    const float cx = (left + right) * 0.5f, cy = (top + bottom) * 0.5f;
    const float u = (right - left) / 34.0f;
    if (active) {
        auto activeFill = LayerBrush(target, dark ? 0x2563EB : 0xE1EEFF, dark ? 0.45f : 0.90f);
        target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(left, top, right, bottom), 10.0f * u, 10.0f * u), activeFill.Get());
    }
    switch (glyph) {
    case HeaderGlyphKind::Search:
        target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 1.2f * u, cy - 1.2f * u), 4.8f * u, 4.8f * u), brush, 1.5f * u);
        target->DrawLine(D2D1::Point2F(cx + 2.4f * u, cy + 2.4f * u), D2D1::Point2F(cx + 6.4f * u, cy + 6.4f * u), brush, 1.6f * u);
        break;
    case HeaderGlyphKind::Close:
        target->DrawLine(D2D1::Point2F(cx - 5.0f * u, cy - 5.0f * u), D2D1::Point2F(cx + 5.0f * u, cy + 5.0f * u), brush, 1.4f * u);
        target->DrawLine(D2D1::Point2F(cx + 5.0f * u, cy - 5.0f * u), D2D1::Point2F(cx - 5.0f * u, cy + 5.0f * u), brush, 1.4f * u);
        break;
    case HeaderGlyphKind::More:
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 6.0f * u, cy), 1.7f * u, 1.7f * u), brush);
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 1.7f * u, 1.7f * u), brush);
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 6.0f * u, cy), 1.7f * u, 1.7f * u), brush);
        break;
    case HeaderGlyphKind::History:
        target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 6.4f * u, 6.4f * u), brush, 1.4f * u);
        target->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx, cy - 4.0f * u), brush, 1.4f * u);
        target->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + 3.0f * u, cy + 1.4f * u), brush, 1.4f * u);
        break;
    case HeaderGlyphKind::Pin:
        target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - 2.6f * u), 3.1f * u, 3.1f * u), brush, 1.4f * u);
        target->DrawLine(D2D1::Point2F(cx, cy + 0.5f * u), D2D1::Point2F(cx, cy + 6.0f * u), brush, 1.4f * u);
        target->DrawLine(D2D1::Point2F(cx - 2.4f * u, cy + 6.0f * u), D2D1::Point2F(cx + 2.4f * u, cy + 6.0f * u), brush, 1.4f * u);
        break;
    }
}

void LayerConversationSearchResults(ID2D1RenderTarget* target, ConversationState& state,
                                    const RECT& viewport, IDWriteTextFormat* small,
                                    ID2D1Brush* secondary, bool dark) {
    const float left = static_cast<float>(viewport.left + Px(state, 4));
    const float width = static_cast<float>(viewport.right - viewport.left - Px(state, 8));
    const std::wstring query = Trim(ReadText(state.input));
    float y = static_cast<float>(viewport.top + Px(state, 6));
    auto titleBrush = LayerBrush(target, dark ? 0xE8EEF6 : 0x1F2329, 1.0f);
    auto cardFill = LayerBrush(target, dark ? 0x1B2433 : 0xFFFFFF, 1.0f);
    auto cardBorder = LayerBrush(target, dark ? 0x2C374A : 0xE1E8F2, 1.0f);
    auto accent = LayerBrush(target, dark ? 0x60A5FA : 0x2B5BFF, 1.0f);
    auto titleFormat = LayerFormat(static_cast<float>(Px(state, 14)), DWRITE_FONT_WEIGHT_SEMI_BOLD);
    if (query.empty()) {
        LayerText(target, L"输入关键词搜索本地聊天记录", small, secondary, left, y, width, Px(state, 22));
        LayerText(target, L"输入后下方会列出匹配的历史对话，按 Enter 或点击打开。", small, secondary,
                  left, y + Px(state, 26), width, Px(state, 22));
        return;
    }
    if (state.searchResults.empty()) {
        LayerText(target, L"没有找到包含「" + query + L"」的聊天记录", small, secondary, left, y, width, Px(state, 22));
        return;
    }
    LayerText(target, L"找到 " + std::to_wstring(state.searchResults.size()) + L" 条相关记录", small, secondary,
              left, y, width, Px(state, 20));
    y += Px(state, 26);
    const float cardH = static_cast<float>(Px(state, 62));
    for (std::size_t i = 0; i < state.searchResults.size(); ++i) {
        if (y + cardH > static_cast<float>(viewport.bottom)) break;
        const auto& result = state.searchResults[i];
        const auto card = D2D1::RoundedRect(D2D1::RectF(left, y, left + width, y + cardH),
            static_cast<float>(Px(state, 12)), static_cast<float>(Px(state, 12)));
        target->FillRoundedRectangle(card, cardFill.Get());
        target->DrawRoundedRectangle(card, cardBorder.Get(), 0.9f);
        target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(
            left + Px(state, 10), y + Px(state, 13), left + Px(state, 13), y + Px(state, 49)), 1.5f, 1.5f), accent.Get());
        LayerText(target, result.title, titleFormat.Get(), titleBrush.Get(),
                  left + Px(state, 22), y + Px(state, 9), width - Px(state, 84), Px(state, 20));
        if (!result.time.empty()) {
            auto timeLayout = LayerLayout(result.time, small, static_cast<float>(Px(state, 60)), static_cast<float>(Px(state, 18)));
            if (timeLayout) {
                timeLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                target->DrawTextLayout(D2D1::Point2F(left + width - Px(state, 70), y + Px(state, 10)),
                                       timeLayout.Get(), secondary, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }
        LayerText(target, result.snippet, small, secondary,
                  left + Px(state, 22), y + Px(state, 33), width - Px(state, 36), Px(state, 20));
        SearchHit hit{};
        hit.bounds = {static_cast<LONG>(left), static_cast<LONG>(y),
                      static_cast<LONG>(left + width), static_cast<LONG>(y + cardH)};
        hit.index = i;
        state.searchHits.push_back(hit);
        y += cardH + static_cast<float>(Px(state, 8));
    }
}

void LayerTimeline(ID2D1RenderTarget* target, ConversationState& state, const RECT& viewport,
                   IDWriteTextFormat* body, IDWriteTextFormat* bold, IDWriteTextFormat* small,
                   ID2D1Brush* text, ID2D1Brush* secondary, bool dark) {
    const int viewportWidth = viewport.right - viewport.left;
    state.contentHeight = ComputeContentHeight(gConversationSurface.dc, state, viewportWidth);
    const int maxScroll = std::max(0, state.contentHeight - (viewport.bottom - viewport.top));
    if (state.scrollToBottom) { state.scrollOffset = maxScroll; state.scrollToBottom = false; }
    state.scrollOffset = std::clamp(state.scrollOffset, 0, maxScroll);

    target->PushAxisAlignedClip(D2D1::RectF(
        static_cast<float>(viewport.left), static_cast<float>(viewport.top),
        static_cast<float>(viewport.right), static_cast<float>(viewport.bottom)), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    const float avatar = static_cast<float>(Px(state, 36));
    const float avatarR = avatar * 0.5f;
    const float gap = static_cast<float>(Px(state, 14));
    const float maxBubble = std::max(static_cast<float>(Px(state, 180)), viewportWidth * 0.74f);
    const float timeRow = static_cast<float>(Px(state, 22));
    auto aiFill = LayerBrush(target, dark ? 0x1B2433 : 0xFFFFFF, 1.0f);
    auto aiBorder = LayerBrush(target, dark ? 0x2C374A : 0xE4EAF3, 1.0f);
    auto aiText = LayerBrush(target, dark ? 0xE8EEF6 : 0x1F2329, 1.0f);
    auto aiMeta = LayerBrush(target, dark ? 0x7C8AA0 : 0x9AA5B4, 0.96f);
    auto userText = LayerBrush(target, 0xFFFFFF, 1.0f);
    auto systemText = LayerBrush(target, dark ? 0x9AA8BC : 0x7B8596, 0.96f);
    auto systemFill = LayerBrush(target, dark ? 0x1A2330 : 0xE9EEF6, 0.96f);
    auto shadow = LayerBrush(target, dark ? 0x000000 : 0x7E8CA0, dark ? 0.34f : 0.10f);
    auto tiny = LayerFormat(static_cast<float>(Px(state, 11)));
    float y = static_cast<float>(viewport.top + Px(state, 10) - state.scrollOffset);
    state.artifactHits.clear();
    state.suggestionHits.clear();
    state.searchHits.clear();
    if (state.searchActive) {
        LayerConversationSearchResults(target, state, viewport, small, secondary, dark);
        target->PopAxisAlignedClip();
        return;
    }

    for (std::size_t entryIndex = 0; entryIndex < state.entries.size(); ++entryIndex) {
        const auto& entry = state.entries[entryIndex];
        const int rowH = EntryHeight(gConversationSurface.dc, state, entry, viewportWidth);
        if (entry.kind == EntryKind::System) {
            const float noteW = std::min(
                static_cast<float>(viewportWidth - Px(state, 40)),
                LayerTextWidth(entry.text, small, static_cast<float>(viewportWidth - Px(state, 80))) + Px(state, 28));
            const float noteH = static_cast<float>(Px(state, 26));
            const float noteX = viewport.left + (viewportWidth - noteW) * 0.5f;
            const float noteY = y + (static_cast<float>(Px(state, 34)) - noteH) * 0.5f;
            const auto pill = D2D1::RoundedRect(
                D2D1::RectF(noteX, noteY, noteX + noteW, noteY + noteH), noteH * 0.5f, noteH * 0.5f);
            target->FillRoundedRectangle(pill, systemFill.Get());
            auto noteLayout = LayerLayout(entry.text, small, noteW - Px(state, 16), noteH);
            if (noteLayout) {
                noteLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                noteLayout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                target->DrawTextLayout(
                    D2D1::Point2F(noteX + Px(state, 8), noteY),
                    noteLayout.Get(), systemText.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
            y += rowH + gap;
            continue;
        }

        const bool user = entry.kind == EntryKind::User;
        const bool thinking = !user && entry.text.empty();
        std::wstring display = entry.text;
        if (thinking) {
            const ULONGLONG tick = GetTickCount64();
            display = L"正在思考" + std::wstring(static_cast<std::size_t>(1 + (tick / 360) % 3), L'.');
        }
        const float textWidth = LayerTextWidth(thinking ? L"正在思考..." : display, body, maxBubble - Px(state, 28));
        const float bubbleW = std::clamp(textWidth + Px(state, 28.0f), static_cast<float>(Px(state, 84)), maxBubble);
        const int extraStack = ArtifactStackHeight(state, entry) + AttachmentStackHeight(state, entry);
        const float bubbleH = std::max(
            static_cast<float>(Px(state, 44)),
            static_cast<float>(rowH - extraStack) - timeRow);
        const float avatarX = user ? viewport.right - avatarR : viewport.left + avatarR;
        const float bubbleLeft = user
            ? viewport.right - avatar - Px(state, 10) - bubbleW
            : viewport.left + avatar + Px(state, 10);
        const float bubbleRadius = static_cast<float>(Px(state, 16));
        const auto bubble = D2D1::RoundedRect(D2D1::RectF(
            bubbleLeft, y, bubbleLeft + bubbleW, y + bubbleH), bubbleRadius, bubbleRadius);
        const auto bubbleShadow = D2D1::RoundedRect(D2D1::RectF(
            bubble.rect.left + 0.5f, bubble.rect.top + 2.0f,
            bubble.rect.right + 0.5f, bubble.rect.bottom + 2.0f), bubbleRadius, bubbleRadius);
        target->FillRoundedRectangle(bubbleShadow, shadow.Get());
        if (user) {
            auto userFill = LayerGradient(
                target,
                D2D1::Point2F(bubble.rect.left, bubble.rect.top),
                D2D1::Point2F(bubble.rect.right, bubble.rect.bottom),
                dark ? 0x2563EB : 0x2BB8FF, 1.0f,
                dark ? 0x3B82F6 : 0x0F86FF, 1.0f);
            if (userFill) target->FillRoundedRectangle(bubble, userFill.Get());
            else {
                auto flatUser = LayerBrush(target, dark ? 0x2F74F0 : 0x1890FF, 1.0f);
                target->FillRoundedRectangle(bubble, flatUser.Get());
            }
        } else {
            target->FillRoundedRectangle(bubble, aiFill.Get());
            target->DrawRoundedRectangle(bubble, aiBorder.Get(), 0.9f);
        }
        LayerAvatarCustom(target, avatarX, y + avatarR, avatarR, user, dark);
        LayerText(target, display, body, user ? userText.Get() : (thinking ? secondary : aiText.Get()),
                  bubble.rect.left + Px(state, 14), bubble.rect.top + Px(state, 11),
                  bubbleW - Px(state, 28), bubbleH - Px(state, 20));
        if (!thinking && !entry.time.empty()) {
            auto timeLayout = LayerLayout(entry.time, tiny.Get(), bubbleW, static_cast<float>(Px(state, 16)));
            if (timeLayout) {
                timeLayout->SetTextAlignment(
                    user ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
                target->DrawTextLayout(
                    D2D1::Point2F(bubble.rect.left, bubble.rect.bottom + Px(state, 3)),
                    timeLayout.Get(), aiMeta.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }

        float stackY = bubble.rect.bottom + timeRow + Px(state, 2);
        if (!entry.attachments.empty()) {
            for (const auto& path : entry.attachments) {
                const float chipH = static_cast<float>(Px(state, 22));
                const auto chip = D2D1::RoundedRect(D2D1::RectF(
                    bubble.rect.left, stackY, bubble.rect.left + bubbleW, stackY + chipH),
                    static_cast<float>(Px(state, 10)), static_cast<float>(Px(state, 10)));
                auto chipFill = LayerBrush(target, dark ? 0x1E293B : 0xEEF3FA, 0.96f);
                target->FillRoundedRectangle(chip, chipFill.Get());
                LayerText(target, L"📎 " + FileNameOnly(path), small, secondary,
                          chip.rect.left + Px(state, 10), chip.rect.top + Px(state, 3),
                          bubbleW - Px(state, 20), chipH);
                stackY += chipH + static_cast<float>(Px(state, 4));
            }
        }

        auto artifactFill = LayerBrush(target, dark ? 0x182336 : 0xEFF5FF, 0.96f);
        auto artifactOutline = LayerBrush(target, dark ? 0x334155 : 0xBFD0EA, 0.92f);
        auto artifactAccent = LayerBrush(target, dark ? 0x60A5FA : 0x5B8BF4, 0.96f);
        for (std::size_t artifactIndex = 0; artifactIndex < entry.artifacts.size(); ++artifactIndex) {
            const auto& artifact = entry.artifacts[artifactIndex];
            const float cardH = static_cast<float>(Px(state, 52));
            const float cardW = std::min(maxBubble, bubbleW + static_cast<float>(Px(state, 24)));
            const auto card = D2D1::RoundedRect(D2D1::RectF(
                bubble.rect.left, stackY, bubble.rect.left + cardW, stackY + cardH),
                static_cast<float>(Px(state, 14)), static_cast<float>(Px(state, 14)));
            target->FillRoundedRectangle(card, artifactFill.Get());
            target->DrawRoundedRectangle(card, artifactOutline.Get(), 0.85f);
            target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(card.rect.left + Px(state, 18.0f), stackY + Px(state, 26.0f)),
                                              Px(state, 8.0f), Px(state, 8.0f)), artifactAccent.Get());
            LayerText(target, artifact.title, bold, text,
                      card.rect.left + Px(state, 34), stackY + Px(state, 10), cardW - Px(state, 44), Px(state, 20));
            LayerText(target, artifact.subtitle, small, secondary,
                      card.rect.left + Px(state, 34), stackY + Px(state, 28), cardW - Px(state, 44), Px(state, 18));
            ArtifactHitTarget hit{};
            hit.bounds = {static_cast<LONG>(card.rect.left), static_cast<LONG>(stackY),
                          static_cast<LONG>(card.rect.left + cardW), static_cast<LONG>(stackY + cardH)};
            hit.entryIndex = entryIndex;
            hit.artifactIndex = artifactIndex;
            state.artifactHits.push_back(hit);
            stackY += cardH + static_cast<float>(Px(state, 4));
        }
        y += rowH + gap;
    }

    if (ConversationShowsSuggestions(state)) {
        LayerText(target, L"你可以直接这样说", small, secondary,
                  viewport.left + Px(state, 4), y, viewportWidth - Px(state, 8), Px(state, 20));
        const float chipTop = y + Px(state, 24);
        const float chipGap = static_cast<float>(Px(state, 10));
        const float chipH = static_cast<float>(Px(state, 38));
        const float cellW = (viewportWidth - chipGap) * 0.5f;
        auto chipFill = LayerBrush(target, dark ? 0x18263D : 0xF0F6FF, 0.98f);
        auto chipBorder = LayerBrush(target, dark ? 0x2D4468 : 0xCFE2FF, 0.96f);
        auto chipText = LayerBrush(target, dark ? 0x9DC0FF : 0x2B5BFF, 0.98f);
        for (int i = 0; i < 4; ++i) {
            const float col = static_cast<float>(i % 2);
            const float row = static_cast<float>(i / 2);
            const float chipLeft = viewport.left + col * (cellW + chipGap);
            const float chipTopY = chipTop + row * (chipH + chipGap);
            const auto chip = D2D1::RoundedRect(
                D2D1::RectF(chipLeft, chipTopY, chipLeft + cellW, chipTopY + chipH),
                static_cast<float>(Px(state, 12)), static_cast<float>(Px(state, 12)));
            target->FillRoundedRectangle(chip, chipFill.Get());
            target->DrawRoundedRectangle(chip, chipBorder.Get(), 0.9f);
            LayerText(target, kConversationSuggestions[i], small, chipText.Get(),
                      chipLeft + Px(state, 14), chipTopY + Px(state, 9),
                      cellW - Px(state, 24), chipH - Px(state, 14));
            SuggestionHit hit{};
            hit.bounds = {static_cast<LONG>(chipLeft), static_cast<LONG>(chipTopY),
                          static_cast<LONG>(chipLeft + cellW), static_cast<LONG>(chipTopY + chipH)};
            hit.text = kConversationSuggestions[i];
            state.suggestionHits.push_back(hit);
        }
        y += Px(state, 118);
    }

    if (state.activity.visible) {
        const float cardW = viewportWidth * 0.76f;
        const float cardH = static_cast<float>(ActivityHeight(state));
        const float left = viewport.left + avatar + Px(state, 10);
        LayerAvatarCustom(target, viewport.left + avatarR, y + avatarR, avatarR, false, dark);
        auto fill = LayerBrush(target, state.activity.failed ? (dark ? 0x2A1718 : 0xFFF5F2) : (dark ? 0x1C2534 : 0xFFFFFF), 1.0f);
        auto outline = LayerBrush(target, state.activity.failed ? (dark ? 0x7F1D1D : 0xF0C3BB) : (dark ? 0x2C374A : 0xE4EAF3), 0.96f);
        const auto card = D2D1::RoundedRect(D2D1::RectF(left, y, left + cardW, y + cardH), Px(state, 16.0f), Px(state, 16.0f));
        target->FillRoundedRectangle(card, fill.Get());
        target->DrawRoundedRectangle(card, outline.Get(), 0.9f);
        LayerText(target, state.activity.title, bold, aiText.Get(), left + Px(state, 18), y + Px(state, 13), cardW - Px(state, 36), Px(state, 24));
        LayerText(target, state.activity.detail, small, secondary, left + Px(state, 18), y + Px(state, 37), cardW - Px(state, 36), Px(state, 20));
        float stepY = y + Px(state, 60);
        for (const auto& step : state.activity.steps) {
            const UINT32 color = step.status == StepStatus::Failed ? 0xEF4444 : step.status == StepStatus::Success ? 0x22C55E : 0x3B82F6;
            auto dot = LayerBrush(target, color, 0.96f);
            target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(left + Px(state, 20), stepY + Px(state, 7)), Px(state, 4.0f), Px(state, 4.0f)), dot.Get());
            const std::wstring prefix = step.status == StepStatus::Success ? L"已完成 · " : step.status == StepStatus::Failed ? L"失败 · " : L"进行中 · ";
            LayerText(target, prefix + step.label, small, secondary, left + Px(state, 32), stepY - Px(state, 3), cardW - Px(state, 50), Px(state, 22));
            stepY += Px(state, 25);
        }
        y += cardH + Px(state, 14);
    }

    if (state.pendingConfirmation) {
        const float cardW = viewportWidth * 0.78f;
        const float cardH = static_cast<float>(ConfirmationHeight(state));
        const float left = viewport.left + avatar + Px(state, 10);
        auto fill = LayerBrush(target, dark ? 0x292018 : 0xFFF9F1, 1.0f);
        auto outline = LayerBrush(target, dark ? 0x92400E : 0xEFCF9E, 0.96f);
        const auto card = D2D1::RoundedRect(D2D1::RectF(left, y, left + cardW, y + cardH), Px(state, 16.0f), Px(state, 16.0f));
        target->FillRoundedRectangle(card, fill.Get());
        target->DrawRoundedRectangle(card, outline.Get(), 0.9f);
        const std::wstring confirmHeading = state.pendingConfirmTitle.empty() ? L"需要你确认" : state.pendingConfirmTitle;
        const std::wstring confirmBody = state.pendingConfirmDetail.empty()
            ? L"这项操作可能删除、覆盖或改变本机内容。确认后鲸鱼才会继续。"
            : state.pendingConfirmDetail;
        LayerText(target, confirmHeading, bold, aiText.Get(), left + Px(state, 18), y + Px(state, 13), cardW - Px(state, 36), Px(state, 24));
        LayerText(target, confirmBody, small, secondary,
                  left + Px(state, 18), y + Px(state, 40), cardW - Px(state, 36), Px(state, 40));
        const int buttonW = Px(state, 92), buttonH = Px(state, 34);
        state.confirmRect = {static_cast<LONG>(left + cardW - buttonW - Px(state, 16)), static_cast<LONG>(y + cardH - buttonH - Px(state, 14)), static_cast<LONG>(left + cardW - Px(state, 16)), static_cast<LONG>(y + cardH - Px(state, 14))};
        state.cancelRect = {state.confirmRect.left - buttonW - Px(state, 10), state.confirmRect.top, state.confirmRect.left - Px(state, 10), state.confirmRect.bottom};
        auto cancelFill = LayerBrush(target, dark ? 0x273244 : 0xEEF1F5, 0.96f);
        auto confirmFill = LayerBrush(target, 0xED684E, 0.96f);
        target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(state.cancelRect.left, state.cancelRect.top, state.cancelRect.right, state.cancelRect.bottom), Px(state, 10.0f), Px(state, 10.0f)), cancelFill.Get());
        target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(state.confirmRect.left, state.confirmRect.top, state.confirmRect.right, state.confirmRect.bottom), Px(state, 10.0f), Px(state, 10.0f)), confirmFill.Get());
        LayerText(target, L"取消", small, aiText.Get(), state.cancelRect.left + Px(state, 30.0f), state.cancelRect.top + Px(state, 8.0f), buttonW - Px(state, 20.0f), buttonH);
        auto white = LayerBrush(target, 0xFFFFFF, 1.0f);
        LayerText(target, L"确认执行", small, white.Get(), state.confirmRect.left + Px(state, 20.0f), state.confirmRect.top + Px(state, 8.0f), buttonW - Px(state, 20.0f), buttonH);
    }

    target->PopAxisAlignedClip();

    if (maxScroll > 0) {
        const float trackTop = viewport.top + Px(state, 8.0f);
        const float trackBottom = viewport.bottom - Px(state, 8.0f);
        const float trackH = trackBottom - trackTop;
        const float thumbH = std::max(static_cast<float>(Px(state, 32)), trackH * (viewport.bottom - viewport.top) / std::max(1, state.contentHeight));
        const float travel = std::max(1.0f, trackH - thumbH);
        const float thumbTop = trackTop + travel * state.scrollOffset / maxScroll;
        auto thumb = LayerBrush(target, dark ? 0x4B5567 : 0xB8C2D0, dark ? 0.70f : 0.55f);
        target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(viewport.right - Px(state, 4.0f), thumbTop, viewport.right - Px(state, 1.0f), thumbTop + thumbH), 2.0f, 2.0f), thumb.Get());
    }
}

bool PresentConversationLayerSurface(HWND hwnd, UINT width, UINT height) {
    auto& s = gConversationSurface;
    RECT wr{};
    if (!GetWindowRect(hwnd, &wr)) return false;
    POINT destination{wr.left, wr.top};
    POINT source{0, 0};
    SIZE size{static_cast<LONG>(width), static_cast<LONG>(height)};
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    return UpdateLayeredWindow(hwnd, nullptr, &destination, &size, s.dc, &source, 0, &blend, ULW_ALPHA) != FALSE;
}

bool RenderConversationLayerSurface(ConversationState& state) {
    RECT client{};
    if (!state.window || !GetClientRect(state.window, &client)) return false;
    const UINT width = static_cast<UINT>(std::max<LONG>(0, client.right));
    const UINT height = static_cast<UINT>(std::max<LONG>(0, client.bottom));
    if (!EnsureConversationLayerSurface(width, height)) return false;

    auto& s = gConversationSurface;
    std::memset(s.bits, 0, static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u);
    RECT bind{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    if (FAILED(s.target->BindDC(s.dc, &bind))) return false;

    auto* target = s.target.Get();
    target->BeginDraw();
    target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target->Clear(D2D1::ColorF(0x000000, 0.0f));

    const bool dark = ui::ResolveDarkModeActive();
    const float w = static_cast<float>(width), h = static_cast<float>(height);
    // QQ-style single-chat surface: fully opaque blue-gray canvas, crisp white header,
    // gradient user bubbles and a white toolbar input card. Opaque fills keep the
    // panel from ghosting over bright windows behind it.
    auto panelFill = LayerGradient(target, D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(0.0f, h),
                                   dark ? 0x111823 : 0xF5F7FB, 1.0f,
                                   dark ? 0x0D131C : 0xEDF1F8, 1.0f);
    auto headerFill = LayerBrush(target, dark ? 0x161E2B : 0xFFFFFF, 1.0f);
    auto outline = LayerBrush(target, dark ? 0x2B3647 : 0xDCE3EE, 1.0f);
    auto divider = LayerBrush(target, dark ? 0xFFFFFF : 0xE3E8F0, dark ? 0.08f : 1.0f);
    auto text = LayerBrush(target, dark ? 0xE8EEF6 : 0x1F2329, 1.0f);
    auto secondary = LayerBrush(target, dark ? 0x94A3B8 : 0x86909C, 1.0f);
    auto inputFill = LayerBrush(target, dark ? 0x18212F : 0xFFFFFF, 1.0f);
    auto inputOutline = LayerBrush(target, dark ? 0x2C374A : 0xE1E8F2, 1.0f);

    const float radius = static_cast<float>(Px(state, 24));
    const auto panel = D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), radius, radius);
    if (panelFill) {
        target->FillRoundedRectangle(panel, panelFill.Get());
    } else {
        auto fallback = LayerBrush(target, dark ? 0x0E141D : 0xF2F4F8, 1.0f);
        target->FillRoundedRectangle(panel, fallback.Get());
    }
    target->DrawRoundedRectangle(panel, outline.Get(), 1.0f);

    const float headerH = static_cast<float>(Px(state, kConversationHeaderHeight));
    target->PushAxisAlignedClip(D2D1::RectF(0.5f, 0.5f, w - 0.5f, headerH), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    target->FillRoundedRectangle(panel, headerFill.Get());
    target->PopAxisAlignedClip();
    target->DrawLine(D2D1::Point2F(0.0f, headerH - 0.5f), D2D1::Point2F(w, headerH - 0.5f), divider.Get(), 1.0f);

    auto titleFormat = LayerFormat(static_cast<float>(Px(state, 18)), DWRITE_FONT_WEIGHT_SEMI_BOLD);
    auto bodyFormat = LayerFormat(static_cast<float>(Px(state, 15)));
    auto boldFormat = LayerFormat(static_cast<float>(Px(state, 15)), DWRITE_FONT_WEIGHT_SEMI_BOLD);
    auto smallFormat = LayerFormat(static_cast<float>(Px(state, 12)));
    auto tinyFormat = LayerFormat(static_cast<float>(Px(state, 11)));

    state.avatarRect = {Px(state, 12), Px(state, 12), Px(state, 58), Px(state, 58)};
    LayerAvatarCustom(target, static_cast<float>(Px(state, 35)), static_cast<float>(Px(state, 35)), static_cast<float>(Px(state, 18)), false, dark);
    const float titleWidth = std::max(
        static_cast<float>(Px(state, 80)),
        static_cast<float>(std::min(Px(state, 250), static_cast<int>(width) - Px(state, 216) - Px(state, 70))));
    LayerText(target, state.headerTitle, titleFormat.Get(), text.Get(), Px(state, 62.0f), Px(state, 14.0f), titleWidth, Px(state, 26.0f));
    auto online = LayerBrush(target, 0x22C55E, 1.0f);
    target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(Px(state, 65.0f), Px(state, 49.0f)), Px(state, 4.0f), Px(state, 4.0f)), online.Get());
    LayerText(target, state.busy ? L"正在工作" : L"在线", smallFormat.Get(), secondary.Get(), Px(state, 76.0f), Px(state, 39.0f), Px(state, 120.0f), Px(state, 18.0f));

    const int iconW = Px(state, 34), iconTop = Px(state, 17);
    state.closeRect = {static_cast<LONG>(width) - Px(state, 48), iconTop, static_cast<LONG>(width) - Px(state, 14), iconTop + iconW};
    state.moreRect = {state.closeRect.left - Px(state, 42), iconTop, state.closeRect.left - Px(state, 8), iconTop + iconW};
    state.historyRect = {state.moreRect.left - Px(state, 42), iconTop, state.moreRect.left - Px(state, 8), iconTop + iconW};
    state.pinRect = {state.historyRect.left - Px(state, 42), iconTop, state.historyRect.left - Px(state, 8), iconTop + iconW};

    // Native child controls do not participate in UpdateLayeredWindow's bitmap.
    // Draw the API selector directly into the same Direct2D surface so its text,
    // border and arrow are guaranteed to be visible on ARM64/x64 alike.
    // Simple mode (default) hides the selector entirely: novices only need one
    // configured profile, and switching profiles starts a new conversation.
    UpdateConversationApiProfileRect(state, static_cast<int>(width));
    if (state.advancedMode) {
        const auto selector = D2D1::RoundedRect(
            D2D1::RectF(
                static_cast<float>(state.apiProfileRect.left),
                static_cast<float>(state.apiProfileRect.top),
                static_cast<float>(state.apiProfileRect.right),
                static_cast<float>(state.apiProfileRect.bottom)),
            static_cast<float>(Px(state, 12)), static_cast<float>(Px(state, 12)));
        auto selectorFill = LayerBrush(target, dark ? 0x1D2737 : 0xF1F4FA, state.busy ? (dark ? 0.55f : 0.60f) : 1.0f);
        auto selectorOutline = LayerBrush(target, dark ? 0x334155 : 0xDCE4EF, state.busy ? 0.40f : 0.96f);
        auto selectorText = LayerBrush(target, dark ? (state.busy ? 0x64748B : 0xCBD5E1) : (state.busy ? 0x8895A8 : 0x5B6B82), 0.98f);
        target->FillRoundedRectangle(selector, selectorFill.Get());
        target->DrawRoundedRectangle(selector, selectorOutline.Get(), 0.9f);

        std::wstring selectedApiName;
        if (state.agent) selectedApiName = state.agent->ProfileName();
        if (selectedApiName.empty()) selectedApiName = state.apiProfiles.empty() ? L"未配置 API" : L"API 配置";
        const std::wstring selectedApiLabel = L"API · " + selectedApiName;
        LayerText(
            target, selectedApiLabel, smallFormat.Get(), selectorText.Get(),
            state.apiProfileRect.left + Px(state, 11.0f),
            state.apiProfileRect.top + Px(state, 8.0f),
            std::max(static_cast<float>(Px(state, 24)),
                     static_cast<float>(state.apiProfileRect.right - state.apiProfileRect.left - Px(state, 32))),
            Px(state, 20.0f));

        const float arrowX = state.apiProfileRect.right - Px(state, 13.0f);
        const float arrowY = (state.apiProfileRect.top + state.apiProfileRect.bottom) * 0.5f;
        target->DrawLine(
            D2D1::Point2F(arrowX - Px(state, 4.0f), arrowY - Px(state, 2.0f)),
            D2D1::Point2F(arrowX, arrowY + Px(state, 2.0f)), selectorText.Get(), 1.3f);
        target->DrawLine(
            D2D1::Point2F(arrowX, arrowY + Px(state, 2.0f)),
            D2D1::Point2F(arrowX + Px(state, 4.0f), arrowY - Px(state, 2.0f)), selectorText.Get(), 1.3f);
    }

    state.searchRect = {state.pinRect.left - Px(state, 42), iconTop, state.pinRect.left - Px(state, 8), iconTop + iconW};
    LayerHeaderIcon(target, secondary.Get(), state.searchRect, HeaderGlyphKind::Search, state.searchActive, dark);
    LayerHeaderIcon(target, secondary.Get(), state.pinRect, HeaderGlyphKind::Pin, state.pinned, dark);
    LayerHeaderIcon(target, secondary.Get(), state.historyRect, HeaderGlyphKind::History, false, dark);
    LayerHeaderIcon(target, secondary.Get(), state.moreRect, HeaderGlyphKind::More, false, dark);
    LayerHeaderIcon(target, secondary.Get(), state.closeRect, HeaderGlyphKind::Close, false, dark);

    const int inputTop = ConversationInputTop(state, static_cast<int>(height));
    state.viewport = {Px(state, 22), static_cast<LONG>(headerH) + Px(state, 6), static_cast<LONG>(width) - Px(state, 22), inputTop - Px(state, 12)};
    LayerTimeline(target, state, state.viewport, bodyFormat.Get(), boldFormat.Get(), smallFormat.Get(), text.Get(), secondary.Get(), dark);

    // Draggable splitter grip between the chat history and the input box.
    {
        const float gripW = static_cast<float>(Px(state, 44));
        const float gripH = static_cast<float>(Px(state, 4));
        const float gripX = (w - gripW) * 0.5f;
        const float gripY = static_cast<float>(inputTop) - Px(state, 10);
        auto gripBrush = LayerBrush(target, dark ? 0x3A4658 : 0xC5D0E0, 0.9f);
        target->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(gripX, gripY, gripX + gripW, gripY + gripH), gripH * 0.5f, gripH * 0.5f),
            gripBrush.Get());
    }

    const auto inputBox = D2D1::RoundedRect(D2D1::RectF(
        static_cast<float>(Px(state, kConversationInputSideMargin)), static_cast<float>(inputTop),
        w - Px(state, kConversationInputSideMargin), static_cast<float>(inputTop + Px(state, state.inputHeight))),
        static_cast<float>(Px(state, 16)), static_cast<float>(Px(state, 16)));
    auto inputShadow = LayerBrush(target, dark ? 0x000000 : 0x7E8CA0, dark ? 0.28f : 0.09f);
    target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(
        inputBox.rect.left + 0.5f, inputBox.rect.top + 2.0f,
        inputBox.rect.right + 0.5f, inputBox.rect.bottom + 2.0f), inputBox.radiusX, inputBox.radiusY), inputShadow.Get());
    target->FillRoundedRectangle(inputBox, inputFill.Get());
    target->DrawRoundedRectangle(inputBox, inputOutline.Get(), 1.0f);

    // QQ-style toolbar row: attach + mic on the left, quiet status hint on the right.
    const int actionTop = inputTop + Px(state, 9);
    const int actionSize = Px(state, 28);
    s.attachRect = {Px(state, 26), actionTop, Px(state, 26) + actionSize, actionTop + actionSize};
    s.micRect = {Px(state, 56), actionTop, Px(state, 56) + actionSize, actionTop + actionSize};
    LayerPaperclip(target, secondary.Get(), Px(state, 40.0f), actionTop + actionSize * 0.5f);
    LayerMic(target, secondary.Get(), Px(state, 70.0f), actionTop + actionSize * 0.5f - Px(state, 1.0f));
    auto toolbarDivider = LayerBrush(target, dark ? 0xFFFFFF : 0xE6ECF4, dark ? 0.07f : 0.9f);
    target->DrawLine(D2D1::Point2F(Px(state, 36.0f), inputTop + Px(state, 40.0f)),
                     D2D1::Point2F(w - Px(state, 36.0f), inputTop + Px(state, 40.0f)), toolbarDivider.Get(), 1.0f);

    state.sendRect = ConversationSendButtonRect(state, static_cast<int>(width), inputTop);
    auto white = LayerBrush(target, 0xFFFFFF, 1.0f);
    const auto sendBox = D2D1::RoundedRect(D2D1::RectF(
        static_cast<float>(state.sendRect.left), static_cast<float>(state.sendRect.top),
        static_cast<float>(state.sendRect.right), static_cast<float>(state.sendRect.bottom)),
        static_cast<float>(Px(state, 12)), static_cast<float>(Px(state, 12)));
    if (state.busy) {
        auto stopFill = LayerBrush(target, dark ? 0x3A475C : 0x9FB0CB, 1.0f);
        target->FillRoundedRectangle(sendBox, stopFill.Get());
        const float cx = (state.sendRect.left + state.sendRect.right) * 0.5f;
        const float cy = (state.sendRect.top + state.sendRect.bottom) * 0.5f;
        const float groupLeft = cx - Px(state, 21.0f);
        target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(
            groupLeft, cy - Px(state, 5.0f), groupLeft + Px(state, 10.0f), cy + Px(state, 5.0f)), 2.0f, 2.0f), white.Get());
        LayerText(target, L"停止", smallFormat.Get(), white.Get(), groupLeft + Px(state, 15.0f), cy - Px(state, 9.0f), Px(state, 30.0f), Px(state, 18.0f));
    } else {
        auto sendFill = LayerGradient(target,
            D2D1::Point2F(static_cast<float>(state.sendRect.left), static_cast<float>(state.sendRect.top)),
            D2D1::Point2F(static_cast<float>(state.sendRect.right), static_cast<float>(state.sendRect.bottom)),
            0x2BB8FF, 1.0f, 0x0F86FF, 1.0f);
        if (sendFill) target->FillRoundedRectangle(sendBox, sendFill.Get());
        else { auto flat = LayerBrush(target, 0x1890FF, 1.0f); target->FillRoundedRectangle(sendBox, flat.Get()); }
        auto sendLabel = LayerLayout(state.searchActive ? L"搜索" : L"发送", smallFormat.Get(),
            static_cast<float>(state.sendRect.right - state.sendRect.left),
            static_cast<float>(state.sendRect.bottom - state.sendRect.top));
        if (sendLabel) {
            sendLabel->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            sendLabel->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            target->DrawTextLayout(
                D2D1::Point2F(static_cast<float>(state.sendRect.left), static_cast<float>(state.sendRect.top)),
                sendLabel.Get(), white.Get());
        }
    }

    const std::wstring inputText = ReadText(state.input);
    const RECT textArea = ConversationInputTextAreaRect(state, static_cast<int>(width), static_cast<int>(height));
    const float inputLeft = static_cast<float>(textArea.left);
    const float inputRight = static_cast<float>(textArea.right);
    const float inputTextTop = static_cast<float>(textArea.top);
    if (!state.pendingAttachments.empty()) {
        float chipY = static_cast<float>(inputTop + Px(state, 42));
        for (const auto& path : state.pendingAttachments) {
            const float chipH = static_cast<float>(Px(state, 20));
            const auto chip = D2D1::RoundedRect(D2D1::RectF(inputLeft, chipY, inputRight, chipY + chipH),
                                                static_cast<float>(Px(state, 10)), static_cast<float>(Px(state, 10)));
            auto chipFill = LayerBrush(target, dark ? 0x1E293B : 0xEAF3FF, 0.96f);
            target->FillRoundedRectangle(chip, chipFill.Get());
            LayerText(target, L"📎 " + FileNameOnly(path), smallFormat.Get(), secondary.Get(),
                      inputLeft + Px(state, 8.0f), chipY + Px(state, 2.0f), inputRight - inputLeft - Px(state, 12.0f), chipH);
            chipY += chipH + static_cast<float>(Px(state, 2));
        }
    }
    const float inputRowHeight = static_cast<float>(std::max<LONG>(Px(state, 36), textArea.bottom - textArea.top));
    const std::wstring cue = state.searchActive ? L"搜索聊天记录…" : state.inputCue;
    const float inputClipBottom = static_cast<float>(inputTop + Px(state, state.inputHeight) - Px(state, 6));
    target->PushAxisAlignedClip(
        D2D1::RectF(inputLeft, inputTextTop, inputRight, inputClipBottom), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    if (inputText.empty()) {
        auto cueLayout = LayerRawLayout(cue, bodyFormat.Get(), inputRight - inputLeft, inputRowHeight * 2.0f);
        if (cueLayout) {
            const float offsetY = ConversationInputTextVerticalOffset(
                cue, bodyFormat.Get(), inputRight - inputLeft, inputRowHeight);
            target->DrawTextLayout(
                D2D1::Point2F(inputLeft, inputTextTop + offsetY),
                cueLayout.Get(), secondary.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    } else {
        auto inputLayout = LayerRawLayout(inputText, bodyFormat.Get(), inputRight - inputLeft, inputRowHeight * 2.0f);
        if (inputLayout) {
            const float offsetY = ConversationInputTextVerticalOffset(
                inputText, bodyFormat.Get(), inputRight - inputLeft, inputRowHeight);
            target->DrawTextLayout(
                D2D1::Point2F(inputLeft, inputTextTop + offsetY),
                inputLayout.Get(), text.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }
    target->PopAxisAlignedClip();

    auto footer = LayerLayout(
        state.searchActive ? L"输入关键词搜索本地聊天记录 · Enter 打开第一条 · Esc 退出搜索"
                           : L"Enter 发送 · Shift + Enter 换行 · Esc 停止 / 收起",
        tinyFormat.Get(), w - Px(state, 80.0f), Px(state, 18.0f));
    if (footer) {
        footer->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        target->DrawTextLayout(D2D1::Point2F(Px(state, 40.0f), h - Px(state, 18.0f)), footer.Get(), secondary.Get());
    }

    const HRESULT result = target->EndDraw();
    if (result == D2DERR_RECREATE_TARGET) { ReleaseConversationLayerSurface(); return false; }
    if (FAILED(result)) return false;

    RECT wr{};
    if (!GetWindowRect(state.window, &wr)) return false;
    POINT destination{wr.left, wr.top};
    POINT source{0, 0};
    SIZE size{static_cast<LONG>(width), static_cast<LONG>(height)};
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;
    return UpdateLayeredWindow(state.window, nullptr, &destination, &size, s.dc, &source, 0, &blend, ULW_ALPHA) != FALSE;
}

void PositionConversationInputProxy(ConversationState& state) {
    if (state.input) input_ime_detail::SyncConversationImeAnchor(state.input);
}

bool ConversationPointInsideRoundedPanel(HWND hwnd, POINT screenPoint, int radius) {
    RECT wr{};
    if (!GetWindowRect(hwnd, &wr)) return true;
    const int width = wr.right - wr.left, height = wr.bottom - wr.top;
    const int x = screenPoint.x - wr.left, y = screenPoint.y - wr.top;
    if (x < 0 || y < 0 || x >= width || y >= height) return false;
    if ((x >= radius && x < width - radius) || (y >= radius && y < height - radius)) return true;
    const int cx = x < radius ? radius : width - radius - 1;
    const int cy = y < radius ? radius : height - radius - 1;
    const int dx = x - cx, dy = y - cy;
    return dx * dx + dy * dy <= radius * radius;
}

} // namespace
} // namespace whaledesk