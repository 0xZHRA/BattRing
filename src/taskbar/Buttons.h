// Where Windows' own taskbar buttons are, so the rings don't cover Start, Widgets or app icons.
// Windows 11 draws them all in one window, so this asks UI Automation, the interface that screen readers use. That can be
// slow, so it runs on its own thread, and only if the user's taskbar has something at its edges.
#pragma once
#include <windows.h>
#include <uiautomation.h>
#include <atomic>
#include <map>
#include <mutex>
#include <thread>
#include <vector>
#include <winrt/base.h>

class TaskbarButtons {
public:
    // The buttons on one taskbar, as of the last look.
    std::vector<RECT> on(HWND bar) {
        std::call_once(started, [this] { std::thread([this] { run(); }).detach(); });
        std::lock_guard lock(guard);
        wanted[bar] = GetTickCount64();
        const auto it = found.find(bar);
        return it == found.end() ? std::vector<RECT>{} : it->second;
    }

    static std::vector<RECT> read(IUIAutomation* automation, HWND bar) {
        winrt::com_ptr<IUIAutomationElement> root;
        winrt::com_ptr<IUIAutomationCondition> buttons;
        winrt::com_ptr<IUIAutomationCacheRequest> cache;
        winrt::com_ptr<IUIAutomationElementArray> all;
        VARIANT type{};
        type.vt = VT_I4;
        type.lVal = UIA_ButtonControlTypeId;
        winrt::check_hresult(automation->ElementFromHandle(bar, root.put()));
        winrt::check_hresult(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, type, buttons.put()));
        winrt::check_hresult(automation->CreateCacheRequest(cache.put()));
        winrt::check_hresult(cache->AddProperty(UIA_BoundingRectanglePropertyId));
        winrt::check_hresult(root->FindAllBuildCache(TreeScope_Descendants, buttons.get(), cache.get(), all.put()));
        std::vector<RECT> list;
        int count = 0;
        if (all) all->get_Length(&count);
        for (int i = 0; i < count; ++i) {
            winrt::com_ptr<IUIAutomationElement> button;
            RECT r{};
            if (SUCCEEDED(all->GetElement(i, button.put())) && SUCCEEDED(button->get_CachedBoundingRectangle(&r)) && r.right > r.left)
                list.push_back(r);
        }
        return list;
    }

private:
    // Centred icons without Widgets leave both edges free.
    static bool edgesInUse() {
        const auto option = [](PCWSTR name) {
            DWORD value = 1, size = sizeof(value);
            RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", name,
                         RRF_RT_REG_DWORD, nullptr, &value, &size);
            return value;
        };
        return option(L"TaskbarAl") == 0 || option(L"TaskbarDa") != 0;
    }

    void run() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        winrt::com_ptr<IUIAutomation> automation;
        for (bool look = true;; Sleep(look ? 3000 : 10000)) {
            std::vector<HWND> bars;
            {
                std::lock_guard lock(guard);
                for (const auto& [bar, when] : wanted)
                    if (GetTickCount64() - when < 12000) bars.push_back(bar);
            }
            look = edgesInUse();
            for (const HWND bar : bars) try {
                std::vector<RECT> list;
                if (look) {
                    if (!automation) winrt::check_hresult(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER,
                                                                           __uuidof(IUIAutomation), automation.put_void()));
                    list = read(automation.get(), bar);
                }
                std::lock_guard lock(guard);
                found[bar] = std::move(list);
            } catch (...) {}
        }
    }

    std::once_flag started;
    std::mutex guard;
    std::map<HWND, ULONGLONG> wanted;
    std::map<HWND, std::vector<RECT>> found;
};
