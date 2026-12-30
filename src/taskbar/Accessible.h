// Lets screen readers and other assistive tools use a window that draws its own controls.
#pragma once
#include <windows.h>
#include <oleacc.h>
#include <string>

struct AccessibleItem {
    std::wstring name;
    long role = 0, state = 0;
    RECT place{}; // on the screen
};

struct AccessibleSource {
    virtual HWND accessibleWindow() const = 0;
    virtual int accessibleCount() const = 0;
    virtual int accessibleFocus() const = 0; // -1 for none
    virtual AccessibleItem accessibleItem(int index) const = 0;
    virtual void accessiblePress(int index) = 0;
};

// One flat list of items. Child IDs are the index plus one. Lives as long as its window's owner, so it isn't counted.
class Accessible final : public IAccessible {
public:
    explicit Accessible(AccessibleSource& s) : source(s) {}

    LRESULT answer(WPARAM w) { return LresultFromObject(__uuidof(IAccessible), w, this); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** object) override {
        const bool known = id == IID_IUnknown || id == IID_IDispatch || id == __uuidof(IAccessible);
        *object = known ? this : nullptr;
        return known ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* count) override { *count = 0; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE get_accParent(IDispatch** parent) override {
        return AccessibleObjectFromWindow(source.accessibleWindow(), DWORD(OBJID_WINDOW), IID_IDispatch, reinterpret_cast<void**>(parent));
    }
    HRESULT STDMETHODCALLTYPE get_accChildCount(long* count) override { *count = source.accessibleCount(); return S_OK; }
    HRESULT STDMETHODCALLTYPE get_accChild(VARIANT, IDispatch** child) override { *child = nullptr; return S_FALSE; }
    HRESULT STDMETHODCALLTYPE get_accName(VARIANT child, BSTR* name) override {
        *name = nullptr;
        if (!valid(child)) return E_INVALIDARG;
        *name = SysAllocString(child.lVal ? source.accessibleItem(child.lVal - 1).name.c_str() : L"BattRing");
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_accRole(VARIANT child, VARIANT* role) override {
        return number(child, role, child.lVal && valid(child) ? source.accessibleItem(child.lVal - 1).role : ROLE_SYSTEM_PANE);
    }
    HRESULT STDMETHODCALLTYPE get_accState(VARIANT child, VARIANT* state) override {
        return number(child, state, child.lVal && valid(child) ? source.accessibleItem(child.lVal - 1).state : STATE_SYSTEM_FOCUSABLE);
    }
    HRESULT STDMETHODCALLTYPE get_accFocus(VARIANT* child) override {
        const int focus = source.accessibleFocus();
        child->vt = focus < 0 ? VT_EMPTY : VT_I4;
        child->lVal = focus + 1;
        return focus < 0 ? S_FALSE : S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_accDefaultAction(VARIANT child, BSTR* action) override {
        *action = valid(child) && child.lVal ? SysAllocString(L"Press") : nullptr;
        return *action ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE accDoDefaultAction(VARIANT child) override {
        if (!valid(child) || !child.lVal) return E_INVALIDARG;
        source.accessiblePress(child.lVal - 1);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE accLocation(long* x, long* y, long* w, long* h, VARIANT child) override {
        if (!valid(child)) return E_INVALIDARG;
        RECT r{};
        if (child.lVal) r = source.accessibleItem(child.lVal - 1).place;
        else GetWindowRect(source.accessibleWindow(), &r);
        *x = r.left, *y = r.top, *w = r.right - r.left, *h = r.bottom - r.top;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE accHitTest(long x, long y, VARIANT* child) override {
        child->vt = VT_I4;
        child->lVal = CHILDID_SELF;
        for (int i = source.accessibleCount(); i-- > 0;)
            if (const RECT r = source.accessibleItem(i).place; PtInRect(&r, {x, y})) { child->lVal = i + 1; break; }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_accValue(VARIANT, BSTR* s) override { *s = nullptr; return S_FALSE; }
    HRESULT STDMETHODCALLTYPE get_accDescription(VARIANT, BSTR* s) override { *s = nullptr; return S_FALSE; }
    HRESULT STDMETHODCALLTYPE get_accHelp(VARIANT, BSTR* s) override { *s = nullptr; return S_FALSE; }
    HRESULT STDMETHODCALLTYPE get_accHelpTopic(BSTR* s, VARIANT, long*) override { *s = nullptr; return S_FALSE; }
    HRESULT STDMETHODCALLTYPE get_accKeyboardShortcut(VARIANT, BSTR* s) override { *s = nullptr; return S_FALSE; }
    HRESULT STDMETHODCALLTYPE get_accSelection(VARIANT* v) override { v->vt = VT_EMPTY; return S_FALSE; }
    HRESULT STDMETHODCALLTYPE accSelect(long, VARIANT) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE accNavigate(long, VARIANT, VARIANT* v) override { v->vt = VT_EMPTY; return S_FALSE; }
    HRESULT STDMETHODCALLTYPE put_accName(VARIANT, BSTR) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE put_accValue(VARIANT, BSTR) override { return E_NOTIMPL; }

private:
    bool valid(const VARIANT& child) const { return child.vt == VT_I4 && child.lVal >= 0 && child.lVal <= source.accessibleCount(); }
    HRESULT number(const VARIANT& child, VARIANT* out, long value) const {
        out->vt = VT_EMPTY;
        if (!valid(child)) return E_INVALIDARG;
        out->vt = VT_I4;
        out->lVal = value;
        return S_OK;
    }
    AccessibleSource& source;
};
