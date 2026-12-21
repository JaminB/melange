// Melange.exe --phone-capture (docs/phone-protocol.md section 9): captures the game's window with
// Windows.Graphics.Capture, scales it to at most 1280x720 NV12 on the GPU, encodes H.264 with Media Foundation (a
// hardware encoder, else Microsoft's software one) and writes the access units to stdout (video.h). Commands come on stdin
// ("key", "rate <kbps>", "stop"); the pipe closing stops it too. It only ever captures a window of
// <game>\WormsMayhem.exe. A process of its own: an encoder driver that fails takes only the video with it.
#include <windows.h>
#include <unknwn.h>

#include <codecapi.h>
#include <d3d11_4.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <strmif.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <wmcodecdsp.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "launcher/phone/video.h"
#include "launcher/util.h"

namespace melange::launcher::phone {
namespace {
namespace wgc = winrt::Windows::Graphics::Capture;
namespace wgd = winrt::Windows::Graphics::DirectX;
using winrt::check_hresult;
using winrt::com_ptr;

constexpr int kFps = 30, kMaxWidth = 1280, kMaxHeight = 720, kGop = kFps * 2;

struct Commands {
    std::atomic<bool> stop{false}, key{false};
    std::atomic<int> rate{0};
};

bool Write(char type, uint64_t pts, const void* data, size_t size) {
    std::string r(kVideoHeader + size, '\0');
    const uint32_t n = static_cast<uint32_t>(size);
    std::memcpy(r.data(), &n, 4);
    r[4] = type;
    std::memcpy(r.data() + 5, &pts, 8);
    if (size) std::memcpy(r.data() + kVideoHeader, data, size);
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    for (size_t at = 0; at < r.size();) {
        DWORD done = 0;
        if (!WriteFile(out, r.data() + at, static_cast<DWORD>(r.size() - at), &done, nullptr) || !done) return false;
        at += done;
    }
    return true;
}
void Note(const std::string& line) { Write('S', 0, line.data(), line.size()); }
void Note(const std::string& what, HRESULT hr) {
    char code[16];
    snprintf(code, sizeof code, " %08lx", static_cast<unsigned long>(hr));
    Note(what + code);
}
int End(const char* why, int code) {
    Write('X', 0, why, std::strlen(why));
    return code;
}

void ReadCommands(Commands* c) {
    std::string line;
    char ch;
    DWORD n = 0;
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    while (ReadFile(in, &ch, 1, &n, nullptr) && n == 1) {
        if (ch != '\n') {
            if (line.size() < 64) line += ch;
            continue;
        }
        if (line == "key") c->key = true;
        else if (line.rfind("rate ", 0) == 0) c->rate = atoi(line.c_str() + 5);
        else if (line == "stop") break;
        line.clear();
    }
    c->stop = true;
}

// ---------------------------------------------------------------- the window

struct Search {
    std::wstring image;   // PathKey of <game>\WormsMayhem.exe
    HWND best = nullptr;
    long long area = 0;
};

bool OfImage(HWND w, const std::wstring& image) {
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    const HANDLE p = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr;
    if (!p) return false;
    std::wstring path(32768, L'\0');
    DWORD n = static_cast<DWORD>(path.size());
    const bool ok = QueryFullProcessImageNameW(p, 0, path.data(), &n) && PathKey(path.substr(0, n)) == image;
    CloseHandle(p);
    return ok;
}

BOOL CALLBACK Consider(HWND w, LPARAM lp) {
    auto* s = reinterpret_cast<Search*>(lp);
    RECT r{};
    if (!IsWindowVisible(w) || GetWindow(w, GW_OWNER) || !GetClientRect(w, &r)) return TRUE;
    const long long area = static_cast<long long>(r.right) * r.bottom;
    // A minimised window has no client area, but is still the game's.
    if ((area >= 200 * 150 || IsIconic(w)) && (!s->best || area > s->area) && OfImage(w, s->image)) {
        s->best = w;
        s->area = area;
    }
    return TRUE;
}

// The client area inside the captured picture, which is the window's visible frame.
RECT ClientInFrame(HWND w, int width, int height) {
    RECT client{}, frame{};
    POINT origin{0, 0};
    GetClientRect(w, &client);
    ClientToScreen(w, &origin);
    if (FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof frame))) GetWindowRect(w, &frame);
    RECT out{origin.x - frame.left, origin.y - frame.top, 0, 0};
    out.left = std::clamp<LONG>(out.left, 0, width);
    out.top = std::clamp<LONG>(out.top, 0, height);
    out.right = std::clamp<LONG>(out.left + client.right, out.left, width);
    out.bottom = std::clamp<LONG>(out.top + client.bottom, out.top, height);
    return out;
}

// ---------------------------------------------------------------- the encoder

class Encoder {
public:
    com_ptr<IMFActivate> activate;   // a hardware encoder; empty: Microsoft's software one
    std::string name;
    uint64_t made = 0;               // access units produced

    Encoder() = default;
    Encoder(Encoder&&) = default;
    ~Encoder() {
        if (mft_) {
            mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            mft_->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
        }
        events_ = nullptr;
        api_ = nullptr;
        mft_ = nullptr;
        if (activate) activate->ShutdownObject();
    }

    bool takesTextures() const { return static_cast<bool>(manager_); }
    bool Ready() const { return !events_ || wanted_ > 0; }

    void Set(const GUID& key, ULONG value, VARTYPE type = VT_UI4) {
        if (!api_) return;
        VARIANT v;
        VariantInit(&v);
        v.vt = type;
        if (type == VT_BOOL) v.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
        else v.ulVal = value;
        api_->SetValue(&key, &v);   // what an encoder does not support it keeps its default for
    }

    // Throws when this encoder cannot be used.
    void Open(ID3D11Device* device, int w, int h, int kbps) {
        width_ = w;
        height_ = h;
        if (activate) check_hresult(activate->ActivateObject(__uuidof(IMFTransform), mft_.put_void()));
        else check_hresult(CoCreateInstance(CLSID_CMSH264EncoderMFT, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IMFTransform), mft_.put_void()));
        com_ptr<IMFAttributes> attrs;
        if (SUCCEEDED(mft_->GetAttributes(attrs.put()))) {
            UINT32 async = 0, d3d = 0;
            attrs->GetUINT32(MF_TRANSFORM_ASYNC, &async);
            attrs->GetUINT32(MF_SA_D3D11_AWARE, &d3d);
            if (async) {
                check_hresult(attrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE));
                events_ = mft_.as<IMFMediaEventGenerator>();
            }
            attrs->SetUINT32(MF_LOW_LATENCY, TRUE);
            if (d3d && events_) {
                UINT token = 0;
                check_hresult(MFCreateDXGIDeviceManager(&token, manager_.put()));
                check_hresult(manager_->ResetDevice(device, token));
                check_hresult(mft_->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(manager_.get())));
            }
        }
        if (mft_->GetStreamIDs(1, &inId_, 1, &outId_) != S_OK) inId_ = outId_ = 0;
        api_ = mft_.try_as<ICodecAPI>();
        Set(CODECAPI_AVLowLatencyMode, 1, VT_BOOL);
        Set(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_CBR);
        Set(CODECAPI_AVEncCommonMeanBitRate, kbps * 1000u);
        Set(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
        Set(CODECAPI_AVEncMPVGOPSize, kGop);

        auto type = [&](const GUID& subtype) {
            com_ptr<IMFMediaType> t;
            check_hresult(MFCreateMediaType(t.put()));
            t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            t->SetGUID(MF_MT_SUBTYPE, subtype);
            MFSetAttributeSize(t.get(), MF_MT_FRAME_SIZE, width_, height_);
            MFSetAttributeRatio(t.get(), MF_MT_FRAME_RATE, kFps, 1);
            MFSetAttributeRatio(t.get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
            t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
            t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
            return t;
        };
        const com_ptr<IMFMediaType> out = type(MFVideoFormat_H264);
        out->SetUINT32(MF_MT_AVG_BITRATE, kbps * 1000u);
        // Constrained Baseline is what the offer asks for; an encoder that only knows Baseline makes the same stream for us.
        out->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_ConstrainedBase);
        if (FAILED(mft_->SetOutputType(outId_, out.get(), 0))) {
            out->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Base);
            check_hresult(mft_->SetOutputType(outId_, out.get(), 0));
        }
        check_hresult(mft_->SetInputType(inId_, type(MFVideoFormat_NV12).get(), 0));
        ReadHeader();
        check_hresult(mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0));
        check_hresult(mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
    }

    // Takes what an asynchronous encoder has to say without waiting.
    void Pump() {
        if (!events_) return;
        for (;;) {
            com_ptr<IMFMediaEvent> e;
            const HRESULT hr = events_->GetEvent(MF_EVENT_FLAG_NO_WAIT, e.put());
            if (hr == MF_E_NO_EVENTS_AVAILABLE) return;
            check_hresult(hr);
            MediaEventType t = MEUnknown;
            HRESULT status = S_OK;
            e->GetType(&t);
            e->GetStatus(&status);
            check_hresult(status);
            if (t == METransformNeedInput) ++wanted_;
            else if (t == METransformHaveOutput) Output(0);
        }
    }

    void Input(IMFSample* sample, uint64_t pts, bool key) {
        if (key) Set(CODECAPI_AVEncVideoForceKeyFrame, 1);
        sample->SetSampleTime(static_cast<LONGLONG>(pts) * 10);
        sample->SetSampleDuration(10'000'000 / kFps);
        check_hresult(mft_->ProcessInput(inId_, sample, 0));
        if (events_) --wanted_;
        else while (Output(pts)) {}
    }

private:
    void ReadHeader() {
        com_ptr<IMFMediaType> t;
        UINT32 size = 0;
        if (FAILED(mft_->GetOutputCurrentType(outId_, t.put())) || FAILED(t->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &size)) || !size || size > 4096)
            return;
        header_.resize(size);
        t->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, reinterpret_cast<UINT8*>(header_.data()), size, &size);
    }

    static bool HasNal(const std::string& au, int type) {
        for (size_t i = 0; i + 3 < au.size(); ++i)
            if (!au[i] && !au[i + 1] && au[i + 2] == 1 && (au[i + 3] & 0x1f) == type) return true;
        return false;
    }

    // One output, if the encoder has one. False: it has none. Throws when the encoder or the pipe fails.
    bool Output(uint64_t pts) {
        MFT_OUTPUT_STREAM_INFO info{};
        check_hresult(mft_->GetOutputStreamInfo(outId_, &info));
        MFT_OUTPUT_DATA_BUFFER data{};
        data.dwStreamID = outId_;
        com_ptr<IMFSample> own;
        if (!(info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES))) {
            com_ptr<IMFMediaBuffer> b;
            check_hresult(MFCreateSample(own.put()));
            check_hresult(MFCreateMemoryBuffer(std::max<DWORD>(info.cbSize, width_ * height_ * 3 / 2), b.put()));
            own->AddBuffer(b.get());
            data.pSample = own.get();
        }
        DWORD status = 0;
        const HRESULT hr = mft_->ProcessOutput(0, 1, &data, &status);
        com_ptr<IMFSample> sample;
        if (own) sample = own;
        else if (data.pSample) sample.attach(data.pSample);
        if (data.pEvents) data.pEvents->Release();
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) return false;
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            com_ptr<IMFMediaType> t;
            check_hresult(mft_->GetOutputAvailableType(outId_, 0, t.put()));
            check_hresult(mft_->SetOutputType(outId_, t.get(), 0));
            ReadHeader();
            return true;
        }
        check_hresult(hr);
        if (!sample) return true;
        com_ptr<IMFMediaBuffer> buffer;
        check_hresult(sample->ConvertToContiguousBuffer(buffer.put()));
        BYTE* bytes = nullptr;
        DWORD size = 0;
        check_hresult(buffer->Lock(&bytes, nullptr, &size));
        std::string au(reinterpret_cast<const char*>(bytes), size);
        buffer->Unlock();
        LONGLONG time = 0;
        if (SUCCEEDED(sample->GetSampleTime(&time))) pts = static_cast<uint64_t>(time / 10);
        if (au.empty()) return true;
        if (header_.empty()) ReadHeader();
        if (HasNal(au, 5) && !HasNal(au, 7)) au.insert(0, header_);   // a decoder can start at any IDR
        ++made;
        if (!Write('F', pts, au.data(), au.size())) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE));
        return true;
    }

    com_ptr<IMFTransform> mft_;
    com_ptr<IMFMediaEventGenerator> events_;   // asynchronous (hardware) encoders
    com_ptr<ICodecAPI> api_;
    com_ptr<IMFDXGIDeviceManager> manager_;
    std::string header_;                       // SPS and PPS
    DWORD inId_ = 0, outId_ = 0;
    int width_ = 0, height_ = 0;
    int wanted_ = 0;                           // inputs an asynchronous encoder has asked for
};

// The encoders to try, best first: the hardware ones of the capturing adapter, then Microsoft's software one.
std::vector<Encoder> Candidates(IDXGIAdapter* adapter, bool softwareOnly) {
    std::vector<Encoder> out;
    DXGI_ADAPTER_DESC desc{};
    adapter->GetDesc(&desc);
    com_ptr<IMFAttributes> attrs;
    check_hresult(MFCreateAttributes(attrs.put(), 1));
    attrs->SetBlob(MFT_ENUM_ADAPTER_LUID, reinterpret_cast<const UINT8*>(&desc.AdapterLuid), sizeof desc.AdapterLuid);
    MFT_REGISTER_TYPE_INFO h264{MFMediaType_Video, MFVideoFormat_H264};
    IMFActivate** found = nullptr;
    UINT32 n = 0;
    if (!softwareOnly &&
        SUCCEEDED(MFTEnum2(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, nullptr, &h264, attrs.get(), &found, &n))) {
        for (UINT32 i = 0; i < n; ++i) {
            Encoder e;
            e.activate.attach(found[i]);
            wchar_t name[256] = L"";
            e.activate->GetString(MFT_FRIENDLY_NAME_Attribute, name, 256, nullptr);
            e.name = "hardware " + Narrow(name);
            out.push_back(std::move(e));
        }
        CoTaskMemFree(found);
    }
    Encoder soft;
    soft.name = "software H264 Encoder MFT";
    out.push_back(std::move(soft));
    return out;
}

// ---------------------------------------------------------------- the pipeline

struct Gpu {
    com_ptr<ID3D11Device> device;
    com_ptr<ID3D11DeviceContext> context;
    com_ptr<IDXGIAdapter> adapter;
};

Gpu OpenGpu() {
    Gpu g;
    check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                                    nullptr, 0, D3D11_SDK_VERSION, g.device.put(), nullptr, g.context.put()));
    g.context.as<ID3D11Multithread>()->SetMultithreadProtected(TRUE);
    check_hresult(g.device.as<IDXGIDevice>()->GetAdapter(g.adapter.put()));
    return g;
}

com_ptr<ID3D11Texture2D> Texture(ID3D11Device* device, int w, int h, DXGI_FORMAT format, UINT bind, D3D11_USAGE usage = D3D11_USAGE_DEFAULT,
                                 UINT cpu = 0) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w;
    d.Height = h;
    d.MipLevels = d.ArraySize = 1;
    d.Format = format;
    d.SampleDesc.Count = 1;
    d.Usage = usage;
    d.BindFlags = bind;
    d.CPUAccessFlags = cpu;
    com_ptr<ID3D11Texture2D> t;
    check_hresult(device->CreateTexture2D(&d, nullptr, t.put()));
    return t;
}

// BGRA of any size into the encoder's NV12, keeping the shape (black bars when the window's shape changed).
class Scaler {
public:
    Scaler(const Gpu& g, int width, int height) : g_(g), width_(width), height_(height) {
        video_ = g_.device.as<ID3D11VideoDevice>();
        vcontext_ = g_.context.as<ID3D11VideoContext>();
    }

    void Convert(ID3D11Texture2D* source, const RECT& crop, ID3D11Texture2D* target) {
        D3D11_TEXTURE2D_DESC d{};
        source->GetDesc(&d);
        if (!processor_ || d.Width != inWidth_ || d.Height != inHeight_) {
            inWidth_ = d.Width;
            inHeight_ = d.Height;
            D3D11_VIDEO_PROCESSOR_CONTENT_DESC c{};
            c.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
            c.InputWidth = d.Width;
            c.InputHeight = d.Height;
            c.OutputWidth = width_;
            c.OutputHeight = height_;
            c.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
            enumerator_ = nullptr;
            processor_ = nullptr;
            check_hresult(video_->CreateVideoProcessorEnumerator(&c, enumerator_.put()));
            check_hresult(video_->CreateVideoProcessor(enumerator_.get(), 0, processor_.put()));
            D3D11_VIDEO_PROCESSOR_COLOR_SPACE in{}, out{};
            out.YCbCr_Matrix = 1;   // BT.709
            out.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
            vcontext_->VideoProcessorSetStreamColorSpace(processor_.get(), 0, &in);
            vcontext_->VideoProcessorSetOutputColorSpace(processor_.get(), &out);
            vcontext_->VideoProcessorSetStreamAutoProcessingMode(processor_.get(), 0, FALSE);
        }
        const long w = crop.right - crop.left, h = crop.bottom - crop.top;
        const double k = std::min(static_cast<double>(width_) / w, static_cast<double>(height_) / h);
        const long ow = std::lround(w * k), oh = std::lround(h * k);
        const RECT dest{(width_ - ow) / 2, (height_ - oh) / 2, (width_ - ow) / 2 + ow, (height_ - oh) / 2 + oh};
        const RECT all{0, 0, width_, height_};
        D3D11_VIDEO_COLOR black{};
        black.YCbCr = {16 / 255.0f, 0.5f, 0.5f, 1.0f};
        vcontext_->VideoProcessorSetStreamSourceRect(processor_.get(), 0, TRUE, &crop);
        vcontext_->VideoProcessorSetStreamDestRect(processor_.get(), 0, TRUE, &dest);
        vcontext_->VideoProcessorSetOutputTargetRect(processor_.get(), TRUE, &all);
        vcontext_->VideoProcessorSetOutputBackgroundColor(processor_.get(), TRUE, &black);

        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC id{};
        id.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC od{};
        od.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        com_ptr<ID3D11VideoProcessorInputView> iv;
        com_ptr<ID3D11VideoProcessorOutputView> ov;
        check_hresult(video_->CreateVideoProcessorInputView(source, enumerator_.get(), &id, iv.put()));
        check_hresult(video_->CreateVideoProcessorOutputView(target, enumerator_.get(), &od, ov.put()));
        D3D11_VIDEO_PROCESSOR_STREAM s{};
        s.Enable = TRUE;
        s.pInputSurface = iv.get();
        check_hresult(vcontext_->VideoProcessorBlt(processor_.get(), ov.get(), 0, 1, &s));
    }

private:
    Gpu g_;
    int width_, height_;
    UINT inWidth_ = 0, inHeight_ = 0;
    com_ptr<ID3D11VideoDevice> video_;
    com_ptr<ID3D11VideoContext> vcontext_;
    com_ptr<ID3D11VideoProcessorEnumerator> enumerator_;
    com_ptr<ID3D11VideoProcessor> processor_;
};

// NV12 textures the encoder reads (a ring: it may still hold the last ones), or their bytes for the software encoder.
class Frames {
public:
    Frames(const Gpu& g, int w, int h, bool textures) : g_(g), width_(w), height_(h), textures_(textures) {
        for (auto& t : ring_) t = Texture(g.device.get(), w, h, DXGI_FORMAT_NV12, D3D11_BIND_RENDER_TARGET);
        if (!textures) staging_ = Texture(g.device.get(), w, h, DXGI_FORMAT_NV12, 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
    }
    ID3D11Texture2D* Next() {
        at_ = (at_ + 1) % ring_.size();
        return ring_[at_].get();
    }

    com_ptr<IMFSample> Sample() {
        com_ptr<IMFSample> sample;
        com_ptr<IMFMediaBuffer> buffer;
        check_hresult(MFCreateSample(sample.put()));
        if (textures_) {
            check_hresult(MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), ring_[at_].get(), 0, FALSE, buffer.put()));
            DWORD size = 0;
            check_hresult(buffer.as<IMF2DBuffer>()->GetContiguousLength(&size));
            buffer->SetCurrentLength(size);
        } else {
            const DWORD size = width_ * height_ * 3 / 2;
            check_hresult(MFCreateMemoryBuffer(size, buffer.put()));
            BYTE* to = nullptr;
            check_hresult(buffer->Lock(&to, nullptr, nullptr));
            g_.context->CopyResource(staging_.get(), ring_[at_].get());
            D3D11_MAPPED_SUBRESOURCE m{};
            const HRESULT hr = g_.context->Map(staging_.get(), 0, D3D11_MAP_READ, 0, &m);
            if (SUCCEEDED(hr)) {
                const BYTE* from = static_cast<const BYTE*>(m.pData);
                for (int y = 0; y < height_ * 3 / 2; ++y) std::memcpy(to + y * width_, from + y * m.RowPitch, width_);
                g_.context->Unmap(staging_.get(), 0);
            }
            buffer->Unlock();
            buffer->SetCurrentLength(size);
            check_hresult(hr);
        }
        sample->AddBuffer(buffer.get());
        return sample;
    }

private:
    Gpu g_;
    int width_, height_;
    bool textures_;
    size_t at_ = 0;
    std::vector<com_ptr<ID3D11Texture2D>> ring_ = std::vector<com_ptr<ID3D11Texture2D>>(6);
    com_ptr<ID3D11Texture2D> staging_;
};

uint64_t Micros() {
    static const LONGLONG freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<uint64_t>(c.QuadPart / freq * 1'000'000 + c.QuadPart % freq * 1'000'000 / freq);
}

int Run(HWND window, int kbps, bool softwareOnly, size_t which, Commands* commands) {
    const Gpu gpu = OpenGpu();
    com_ptr<::IInspectable> inspectable;
    check_hresult(CreateDirect3D11DeviceFromDXGIDevice(gpu.device.as<IDXGIDevice>().get(), inspectable.put()));
    const auto device = inspectable.as<wgd::Direct3D11::IDirect3DDevice>();

    wgc::GraphicsCaptureItem item{nullptr};
    auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
    check_hresult(interop->CreateForWindow(window, winrt::guid_of<wgc::GraphicsCaptureItem>(), winrt::put_abi(item)));
    auto size = item.Size();
    auto pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(device, wgd::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size);
    auto session = pool.CreateCaptureSession(item);
    // No mouse pointer, and no yellow frame around the game where Windows lets it be turned off.
    try { session.IsCursorCaptureEnabled(false); } catch (const winrt::hresult_error&) {}
    try { session.IsBorderRequired(false); } catch (const winrt::hresult_error&) {}
    session.StartCapture();

    com_ptr<ID3D11Texture2D> latest;   // the last picture, kept while a still or minimised window gives no new one
    RECT crop{};
    std::unique_ptr<Scaler> scaler;
    std::unique_ptr<Frames> frames;
    std::vector<Encoder> candidates = Candidates(gpu.adapter.get(), softwareOnly);
    if (which >= candidates.size()) return End("failed", 3);
    std::unique_ptr<Encoder> encoder;
    int width = 0, height = 0;
    uint64_t sent = 0, opened = 0;
    uint64_t usable = Micros();   // when there last was a picture to send
    bool fresh = false;
    bool minimised = false;

    const HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    while (!commands->stop) {
        if (!IsWindow(window)) return End("no_window", 0);
        // A minimised game gives no new pictures: the phone is told, so that it does not take the last one for now.
        if (const bool iconic = IsIconic(window) != 0; iconic != minimised) {
            minimised = iconic;
            Write('M', 0, minimised ? "1" : "0", 1);
        }

        wgc::Direct3D11CaptureFrame frame{nullptr};
        while (auto f = pool.TryGetNextFrame()) frame = f;
        if (frame) {
            const auto content = frame.ContentSize();
            com_ptr<ID3D11Texture2D> texture;
            auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
            check_hresult(access->GetInterface(__uuidof(ID3D11Texture2D), texture.put_void()));
            D3D11_TEXTURE2D_DESC have{}, keep{};
            texture->GetDesc(&have);
            if (latest) latest->GetDesc(&keep);
            if (!latest || keep.Width != have.Width || keep.Height != have.Height)
                latest = Texture(gpu.device.get(), have.Width, have.Height, have.Format, D3D11_BIND_RENDER_TARGET);
            gpu.context->CopyResource(latest.get(), texture.get());
            if (!IsIconic(window))
                crop = ClientInFrame(window, std::min<int>(content.Width, have.Width), std::min<int>(content.Height, have.Height));
            fresh = true;
            frame.Close();
            if (content.Width != size.Width || content.Height != size.Height) {
                size = content;
                if (size.Width > 0 && size.Height > 0) pool.Recreate(device, wgd::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size);
            }
        }
        const uint64_t now = Micros();
        const long cw = crop.right - crop.left, ch = crop.bottom - crop.top;
        if (!latest || cw < 16 || ch < 16) {
            // No picture to send: minimised from the start, a window that cannot be captured, or, for a moment, one being restored.
            if (now - usable > 4'000'000) return End("no_window", 0);
        } else {
            usable = now;
            if (!width) {
                const double k = std::min({1.0, static_cast<double>(kMaxWidth) / cw, static_cast<double>(kMaxHeight) / ch});
                width = std::max(128, static_cast<int>(std::lround(cw * k)) & ~1);
                height = std::max(96, static_cast<int>(std::lround(ch * k)) & ~1);
                scaler = std::make_unique<Scaler>(gpu, width, height);
            }
            if (!encoder) {
                auto e = std::make_unique<Encoder>(std::move(candidates[which]));
                try {
                    e->Open(gpu.device.get(), width, height, kbps);
                    frames = std::make_unique<Frames>(gpu, width, height, e->takesTextures());
                    encoder = std::move(e);
                    opened = now;
                    Note("encoder: " + encoder->name + ", " + std::to_string(width) + "x" + std::to_string(height));
                } catch (const winrt::hresult_error& err) {
                    Note("encoder refused: " + e->name, err.code());
                    return End("next", 0);
                }
            }
            try {
                if (const int rate = commands->rate.exchange(0); rate > 0) {
                    kbps = std::clamp(rate, kVideoMinKbps, kVideoMaxKbps);
                    encoder->Set(CODECAPI_AVEncCommonMeanBitRate, kbps * 1000u);
                }
                encoder->Pump();
                // A new picture goes at once, at most about 30 a second; a still window repeats its last one at that rate.
                const uint64_t since = now - sent;
                if (encoder->Ready() && since >= (fresh ? 1'000'000u / kFps - 1500 : 1'000'000u / kFps + 2000)) {
                    scaler->Convert(latest.get(), crop, frames->Next());
                    encoder->Input(frames->Sample().get(), now, commands->key.exchange(false));
                    encoder->Pump();
                    sent = now;
                    fresh = false;
                }
                // An encoder that takes pictures and gives nothing back does not work here.
                if (!encoder->made && now - opened > 1'500'000) throw winrt::hresult_error(E_FAIL);
            } catch (const winrt::hresult_error& err) {
                if (err.code() == HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE)) break;
                Note("encoder failed: " + encoder->name, err.code());
                return End("next", 0);
            }
        }
        LARGE_INTEGER due;
        due.QuadPart = -15'000;   // 1.5 ms
        if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 20);
        else Sleep(2);
    }
    encoder.reset();
    session.Close();
    pool.Close();
    return 0;
}
}  // namespace

int CaptureMain(const std::vector<std::wstring>& args) {
    std::wstring game;
    int kbps = kVideoStartKbps;
    bool software = false;
    size_t which = 0;
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == L"--game" && i + 1 < args.size()) game = FullPath(args[++i]);
        else if (args[i] == L"--kbps" && i + 1 < args.size()) kbps = std::clamp(_wtoi(args[++i].c_str()), kVideoMinKbps, kVideoMaxKbps);
        else if (args[i] == L"--encoder" && i + 1 < args.size()) which = static_cast<size_t>(std::clamp(_wtoi(args[++i].c_str()), 0, 100));
        else if (args[i] == L"--software") software = true;
    }
    if (game.empty()) return 2;
    // Physical pixels everywhere: the captured picture and the client rectangle have to agree.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // These are delay loaded: a Windows without media features (the N editions) runs Melange without video.
    for (const wchar_t* dll : {L"d3d11.dll", L"mfplat.dll"})
        if (!LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) return End("failed", 3);

    static Commands commands;
    std::thread(ReadCommands, &commands).detach();

    Search s{PathKey(game + L"\\WormsMayhem.exe")};
    EnumWindows(&Consider, reinterpret_cast<LPARAM>(&s));
    if (!s.best) return End("no_window", 0);
    try {
        winrt::init_apartment();
        if (!wgc::GraphicsCaptureSession::IsSupported()) return End("failed", 3);
        check_hresult(MFStartup(MF_VERSION, MFSTARTUP_LITE));
        const int rc = Run(s.best, kbps, software, which, &commands);
        MFShutdown();
        return rc;
    } catch (const winrt::hresult_error& e) {
        Note("capture failed", e.code());
        return End("failed", 3);
    }
}
}  // namespace melange::launcher::phone
