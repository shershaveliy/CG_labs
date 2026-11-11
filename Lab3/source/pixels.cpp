#include "pixels.hpp" // Тип результата, общий для Windows и Linux
#include <stdexcept>
#include <string>

#ifdef _WIN32 // На Windows PNG декодирует WIC
#define NOMINMAX
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <filesystem>

Pixels decodePng(const char* filename) {
    using Microsoft::WRL::ComPtr;

    // COM инициализируется на время загрузки и освобождается в деструкторе
    struct ComSession {
        HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ~ComSession() { if (SUCCEEDED(result)) CoUninitialize(); }
    } com;

    // Общая проверка HRESULT с именем файла в сообщении
    const auto require = [filename](HRESULT hr) {
        if (FAILED(hr)) throw std::runtime_error(std::string("WIC: cannot load ") + filename + ", HRESULT " + std::to_string(hr));
        };

    if (com.result != RPC_E_CHANGED_MODE) require(com.result);

    // Создаём WIC-фабрику и декодер PNG
    ComPtr<IWICImagingFactory> factory;
    require(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.GetAddressOf())));

    const std::filesystem::path path(filename);
    ComPtr<IWICBitmapDecoder> decoder;
    require(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf()));

    ComPtr<IWICBitmapFrameDecode> frame;
    require(decoder->GetFrame(0, frame.GetAddressOf()));

    UINT width = 0, height = 0;
    require(frame->GetSize(&width, &height));

    // Ограничиваем разумный размер текстуры
    if (width == 0 || height == 0 || width > 8192 || height > 8192) throw std::runtime_error("Unexpected texture size");

    // Приводим изображение к RGBA8 и копируем плотные строки
    ComPtr<IWICFormatConverter> converter;
    require(factory->CreateFormatConverter(converter.GetAddressOf()));
    require(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));

    Pixels out{ width, height, std::vector<uint8_t>(size_t(width) * height * 4) };
    require(converter->CopyPixels(nullptr, width * 4, UINT(out.rgba.size()), out.rgba.data()));

    return out;
}
#else // На Linux используется libpng
#include <png.h>

Pixels decodePng(const char* filename) {
    // RAII-обёртка для освобождения внутренних данных libpng
    struct PngHandle {
        png_image image{};
        ~PngHandle() { png_image_free(&image); }
    } png;

    png.image.version = PNG_IMAGE_VERSION;

    // Читаем заголовок и размеры
    if (!png_image_begin_read_from_file(&png.image, filename)) {
        throw std::runtime_error(std::string(filename) + ": " + png.image.message);
    }

    const auto w = png.image.width, h = png.image.height;
    if (w == 0 || h == 0 || w > 8192 || h > 8192) throw std::runtime_error("Unexpected texture size");

    // Просим RGBA8 и читаем плотно упакованные строки
    png.image.format = PNG_FORMAT_RGBA;
    Pixels out{ w, h, std::vector<uint8_t>(size_t(w) * h * 4) };
    if (!png_image_finish_read(&png.image, nullptr, out.rgba.data(), 0, nullptr)) {
        throw std::runtime_error(std::string(filename) + ": " + png.image.message);
    }

    return out;
}
#endif