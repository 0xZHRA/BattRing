#pragma once
// The battery level that Windows itself keeps for each physical device.
//
// DeviceInformation::FindAllAsync gives the same list, but Windows loses about 80 KB each time it is asked for device
// containers. DevGetObjects doesn't, and is faster. The compiler's headers lack it, so its types are declared here.
namespace devquery {
struct PropertyKey { DEVPROPKEY key; int store; PCWSTR locale; };
struct Property { PropertyKey key; DEVPROPTYPE type; ULONG size; void const* data; };
struct Object { int type; PCWSTR id; ULONG count; Property const* properties; };
constexpr int containers=2;
constexpr ULONG localized=4;
using Get=HRESULT(WINAPI*)(int,ULONG,ULONG,PropertyKey const*,ULONG,void const*,ULONG*,Object const**);
using Free=void(WINAPI*)(ULONG,Object const*);

// A whole number from 0 to 100, or -1.
static int percent(Property const& p) {
    ULONG n=0;
    if(!p.data||(p.type!=DEVPROP_TYPE_BYTE&&p.type!=DEVPROP_TYPE_UINT16&&p.type!=DEVPROP_TYPE_UINT32&&p.type!=DEVPROP_TYPE_INT32)||
       p.size>sizeof n)return -1;
    memcpy(&n,p.data,p.size);
    return n<=100?int(n):-1;
}
static bool isTrue(Property const& p) {
    return p.type==DEVPROP_TYPE_BOOLEAN&&p.data&&*static_cast<BYTE const*>(p.data);
}
}

[[maybe_unused]] static void containerBatteries(Devices& devices) {
    using namespace devquery;
    static const auto library=GetModuleHandleW(L"cfgmgr32.dll");
    static const auto get=reinterpret_cast<Get>(reinterpret_cast<void*>(GetProcAddress(library,"DevGetObjects")));
    static const auto release=reinterpret_cast<Free>(reinterpret_cast<void*>(GetProcAddress(library,"DevFreeObjects")));
    static const auto wanted=[] {
        std::array<PropertyKey,4> keys{};
        PCWSTR const names[]{wirelessBattery,L"System.Devices.Connected",L"System.Devices.LocalMachine",L"System.ItemNameDisplay"};
        for(size_t i=0;i<keys.size();++i){
            PROPERTYKEY key{};
            check_hresult(PSGetPropertyKeyFromName(names[i],&key));
            keys[i].key={key.fmtid,key.pid};
        }
        return keys;
    }();
    if(!get||!release)throw_hresult(E_NOTIMPL);
    ULONG count=0;
    Object const* objects=nullptr;
    check_hresult(get(containers,localized,ULONG(wanted.size()),wanted.data(),0,nullptr,&count,&objects));
    for(ULONG i=0;i<count;++i){
        auto const& object=objects[i];
        if(object.count!=wanted.size())continue;
        auto const* p=object.properties;  // In the order of the names above.
        const int level=percent(p[0]);
        if(level<0||!isTrue(p[1])||isTrue(p[2]))continue;
        auto id=parseContainer(object.id);
        if(id.empty())continue;
        auto& d=devices[id];
        if(p[3].type==DEVPROP_TYPE_STRING&&p[3].data)d.name=cleanName(static_cast<PCWSTR>(p[3].data));
        d.level=level;
    }
    release(count,objects);
}
