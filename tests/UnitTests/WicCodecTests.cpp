#include <windows.h>
#include <wincodec.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <wil/com.h>
#include <wil/stl.h>
#include <wil/registry.h>
#include <wil/resource.h>
#include <wil/win32_helpers.h>

#include "WicCodec/Guids.h"

namespace
{
    using DllGetClassObjectFn = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**);
    using DllFunctionFn = HRESULT(STDAPICALLTYPE*)();

    std::filesystem::path CodecPath()
    {
        const std::filesystem::path exe = wil::GetModuleFileNameW<std::wstring>(nullptr);
        return exe.parent_path() / L"ParityHeif.dll";
    }

    // The codec DLL built next to the test executable, loaded without registration.
    class CodecModule
    {
    public:
        CodecModule() : module_(LoadLibraryExW(CodecPath().c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS))
        {
        }

        bool IsLoaded() const
        {
            return module_.is_valid();
        }

        template <typename Function>
        Function Get(const char* name) const
        {
            return reinterpret_cast<Function>(GetProcAddress(module_.get(), name));
        }

        HRESULT CreateDecoder(IWICBitmapDecoder** decoder) const
        {
            wil::com_ptr<IClassFactory> factory;
            RETURN_IF_FAILED(Get<DllGetClassObjectFn>("DllGetClassObject")(CLSID_ParityHeifDecoder,
                                                                            IID_PPV_ARGS(&factory)));
            return factory->CreateInstance(nullptr, IID_PPV_ARGS(decoder));
        }

    private:
        wil::unique_hmodule module_;
    };

    class WicCodec : public testing::Test
    {
    protected:
        void SetUp() override
        {
            ASSERT_TRUE(codec_.IsLoaded()) << "ParityHeif.dll not found next to the test executable";
        }

        CodecModule codec_;
    };

    TEST_F(WicCodec, ExportsComServerEntryPoints)
    {
        for (const char* name : {"DllGetClassObject", "DllCanUnloadNow", "DllRegisterServer", "DllUnregisterServer"})
        {
            EXPECT_NE(codec_.Get<FARPROC>(name), nullptr) << name;
        }
    }

    TEST_F(WicCodec, CreatesDecoderThroughClassFactory)
    {
        wil::com_ptr<IWICBitmapDecoder> decoder;
        ASSERT_HRESULT_SUCCEEDED(codec_.CreateDecoder(&decoder));

        GUID container{};
        ASSERT_HRESULT_SUCCEEDED(decoder->GetContainerFormat(&container));
        EXPECT_EQ(container, GUID_ContainerFormatHeif);
        EXPECT_FALSE(decoder.try_query<IWICBitmapFrameDecode>());
    }

    TEST_F(WicCodec, RejectsUnknownClass)
    {
        wil::com_ptr<IClassFactory> factory;

        const HRESULT hr =
            codec_.Get<DllGetClassObjectFn>("DllGetClassObject")(CLSID_WICImagingFactory, IID_PPV_ARGS(&factory));

        EXPECT_EQ(hr, CLASS_E_CLASSNOTAVAILABLE);
    }

    TEST_F(WicCodec, SkeletonDecoderDeclinesEveryFile)
    {
        wil::com_ptr<IWICBitmapDecoder> decoder;
        ASSERT_HRESULT_SUCCEEDED(codec_.CreateDecoder(&decoder));
        wil::com_ptr<IStream> stream;
        ASSERT_HRESULT_SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream));

        DWORD capability = ~0u;
        EXPECT_HRESULT_SUCCEEDED(decoder->QueryCapability(stream.get(), &capability));
        EXPECT_EQ(capability, 0u);

        UINT frames = 1;
        EXPECT_EQ(decoder->GetFrameCount(&frames), WINCODEC_ERR_NOTINITIALIZED);
        EXPECT_EQ(frames, 0u);
    }

    TEST_F(WicCodec, CanUnloadOnlyWithoutLiveObjects)
    {
        const auto canUnloadNow = codec_.Get<DllFunctionFn>("DllCanUnloadNow");
        wil::com_ptr<IWICBitmapDecoder> decoder;
        ASSERT_HRESULT_SUCCEEDED(codec_.CreateDecoder(&decoder));

        EXPECT_EQ(canUnloadNow(), S_FALSE);
        decoder.reset();
        EXPECT_EQ(canUnloadNow(), S_OK);
    }

    // Redirects HKEY_LOCAL_MACHINE to a scratch key under HKEY_CURRENT_USER for the lifetime of the
    // fixture, so registration can be tested without administrator rights or side effects.
    class WicCodecRegistration : public WicCodec
    {
    protected:
        static constexpr wchar_t kOtherDecoder[] = L"{11111111-2222-3333-4444-555555555555}";

        void SetUp() override
        {
            WicCodec::SetUp();
            scratchPath_ = L"Software\\ParityHevcExtensionTests\\" + std::to_wstring(GetCurrentProcessId());
            RegDeleteTreeW(HKEY_CURRENT_USER, scratchPath_.c_str());
            scratch_ = wil::reg::create_unique_key(HKEY_CURRENT_USER, scratchPath_.c_str(),
                                                   wil::reg::key_access::readwrite);
            ASSERT_EQ(RegOverridePredefKey(HKEY_LOCAL_MACHINE, scratch_.get()), ERROR_SUCCESS);
        }

        void TearDown() override
        {
            RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr);
            scratch_.reset();
            RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\ParityHevcExtensionTests");
            RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\ParityHevcExtensionTests");
        }

        HRESULT Register() const
        {
            return codec_.Get<DllFunctionFn>("DllRegisterServer")();
        }

        HRESULT Unregister() const
        {
            return codec_.Get<DllFunctionFn>("DllUnregisterServer")();
        }

        bool KeyExists(const std::wstring& path) const
        {
            wil::unique_hkey key;
            return RegOpenKeyExW(scratch_.get(), path.c_str(), 0, KEY_READ, &key) == ERROR_SUCCESS;
        }

        std::optional<std::wstring> String(const std::wstring& path, const wchar_t* name) const
        {
            return wil::reg::try_get_value_string(scratch_.get(), path.c_str(), name);
        }

        std::optional<DWORD> Dword(const std::wstring& path, const wchar_t* name) const
        {
            return wil::reg::try_get_value_dword(scratch_.get(), path.c_str(), name);
        }

        std::vector<BYTE> Binary(const std::wstring& path, const wchar_t* name) const
        {
            return wil::reg::get_value_binary(scratch_.get(), path.c_str(), name, REG_BINARY);
        }

        static std::wstring DecoderKey()
        {
            return std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + parity::wic::kDecoderClsid;
        }

        static std::wstring CategoryInstances()
        {
            return L"SOFTWARE\\Classes\\CLSID\\{7ED96837-96F0-4812-B211-F13C24117ED3}\\Instance";
        }

        std::wstring scratchPath_;
        wil::unique_hkey scratch_;
    };

    TEST_F(WicCodecRegistration, RegistersComServerAndWicDecoder)
    {
        ASSERT_HRESULT_SUCCEEDED(Register());

        const auto server = DecoderKey() + L"\\InprocServer32";
        EXPECT_EQ(String(server, nullptr), CodecPath().wstring());
        EXPECT_EQ(String(server, L"ThreadingModel"), L"Both");

        EXPECT_EQ(String(DecoderKey(), L"FriendlyName"), parity::wic::kDecoderFriendlyName);
        EXPECT_EQ(String(DecoderKey(), L"ContainerFormat"), L"{E1E62521-6787-405B-A339-500715B5763F}");
        EXPECT_EQ(String(DecoderKey(), L"Vendor"), parity::wic::kVendorGuid);
        EXPECT_EQ(String(DecoderKey(), L"FileExtensions"), L".heic,.heif,.hif");
        EXPECT_TRUE(KeyExists(DecoderKey() + L"\\Formats\\{6FDDC324-4E03-4BFE-B185-3D77768DC90E}"));
        EXPECT_TRUE(KeyExists(DecoderKey() + L"\\Formats\\{6FDDC324-4E03-4BFE-B185-3D77768DC90F}"));

        const auto instance = CategoryInstances() + L"\\" + parity::wic::kDecoderClsid;
        EXPECT_EQ(String(instance, L"CLSID"), parity::wic::kDecoderClsid);
        EXPECT_EQ(String(instance, L"FriendlyName"), parity::wic::kDecoderFriendlyName);
    }

    TEST_F(WicCodecRegistration, RegistersPatternForEachHeifBrand)
    {
        ASSERT_HRESULT_SUCCEEDED(Register());

        std::vector<std::string> brands;
        for (int index = 0; KeyExists(DecoderKey() + L"\\Patterns\\" + std::to_wstring(index)); ++index)
        {
            const auto pattern = DecoderKey() + L"\\Patterns\\" + std::to_wstring(index);
            EXPECT_EQ(Dword(pattern, L"Position"), 4u);
            EXPECT_EQ(Dword(pattern, L"Length"), 8u);
            EXPECT_EQ(Dword(pattern, L"EndOfStream"), 0u);
            EXPECT_EQ(Binary(pattern, L"Mask"), std::vector<BYTE>(8, 0xFF));

            const auto bytes = Binary(pattern, L"Pattern");
            ASSERT_EQ(bytes.size(), 8u);
            EXPECT_EQ(std::string(bytes.begin(), bytes.begin() + 4), "ftyp");
            brands.emplace_back(bytes.begin() + 4, bytes.end());
        }

        const std::vector<std::string> expected{"heic", "heix", "heim", "heis", "hevc",
                                                "hevx", "hevm", "hevs", "mif1", "msf1"};
        EXPECT_EQ(brands, expected);
    }

    TEST_F(WicCodecRegistration, UnregisterRemovesOnlyOwnEntries)
    {
        wil::reg::create_unique_key(scratch_.get(), (CategoryInstances() + L"\\" + kOtherDecoder).c_str());
        ASSERT_HRESULT_SUCCEEDED(Register());

        ASSERT_HRESULT_SUCCEEDED(Unregister());

        EXPECT_FALSE(KeyExists(DecoderKey()));
        EXPECT_FALSE(KeyExists(CategoryInstances() + L"\\" + parity::wic::kDecoderClsid));
        EXPECT_TRUE(KeyExists(CategoryInstances() + L"\\" + kOtherDecoder));
    }

    TEST_F(WicCodecRegistration, UnregisterSucceedsWhenNotRegistered)
    {
        EXPECT_HRESULT_SUCCEEDED(Unregister());
        EXPECT_HRESULT_SUCCEEDED(Unregister());
    }

    TEST_F(WicCodecRegistration, RegisterIsRepeatable)
    {
        ASSERT_HRESULT_SUCCEEDED(Register());
        ASSERT_HRESULT_SUCCEEDED(Register());

        EXPECT_EQ(String(DecoderKey() + L"\\InprocServer32", nullptr), CodecPath().wstring());
    }
}
