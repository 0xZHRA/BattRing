// Read-only, standard Windows battery sources. No pairing, HID input sampling,
// controller input queries, notification subscriptions or custom BLE writes.
#include <bluetoothleapis.h>
#include <xinput.h>
#include <winrt/Windows.Devices.Power.h>
#include <winrt/Windows.System.Power.h>
#include <winrt/Windows.Gaming.Input.h>
#include <winrt/Windows.Foundation.h>

static int capacityPercent(int remaining,int full) {
    // Reject qualitative controller buckets and missing/invalid capacities.
    if(full<100 || remaining<0 || remaining>full)return -1;
    return int((int64_t(remaining)*100+full/2)/full);
}
static int powerLevel(Windows::Devices::Power::BatteryReport const& r) {
    if(!r || r.Status()==Windows::System::Power::BatteryStatus::NotPresent)return -1;
    auto full=r.FullChargeCapacityInMilliwattHours(), left=r.RemainingCapacityInMilliwattHours();
    return full && left ? capacityPercent(left.Value(),full.Value()) : -1;
}
// XInput identifies a user slot, not a PnP container. Never join by index
// or copy a level between multiple controllers with similar names.
static wstring batteryBand(DWORD result,XINPUT_BATTERY_INFORMATION info) {
    if(result!=ERROR_SUCCESS || (info.BatteryType!=BATTERY_TYPE_ALKALINE &&
        info.BatteryType!=BATTERY_TYPE_NIMH))return {};
    switch(info.BatteryLevel) {
        case BATTERY_LEVEL_EMPTY: return L"Empty";
        case BATTERY_LEVEL_LOW: return L"Low";
        case BATTERY_LEVEL_MEDIUM: return L"Medium";
        case BATTERY_LEVEL_FULL: return L"Full";
        default: return {};
    }
}
static void recordSlot(Devices& items,DWORD slot,DWORD result,XINPUT_BATTERY_INFORMATION info) {
    auto band=batteryBand(result,info);
    if(band.empty() || slot>=XUSER_MAX_COUNT)return;
    auto& d=items[L"xinput:"+std::to_wstring(slot)];
    d.name=L"XInput controller "+std::to_wstring(slot+1);
    d.chargeBand=band;
    d.bandTime=sampleTime();
}
static void slotBatteries(Devices& items) {
    for(DWORD slot=0;slot<XUSER_MAX_COUNT;++slot) {
        XINPUT_BATTERY_INFORMATION info{};
        auto result=XInputGetBatteryInformation(slot,BATTERY_DEVTYPE_GAMEPAD,&info);
        recordSlot(items,slot,result,info);
    }
}
static void gameBatteries(Devices& items) {
    using Windows::Gaming::Input::RawGameController;
    for(auto const& pad:RawGameController::RawGameControllers())try{
        auto id=wstring(pad.NonRoamableId());
        if(id.empty())continue;
        int n=-1;
        try{ n=powerLevel(pad.TryGetBatteryReport()); }catch(...){}
        if(!pad.IsWireless() && n<0)continue;
        auto& d=items[L"pad:"+id];
        d.name=cleanName(pad.DisplayName().c_str());
        if(d.name.empty())d.name=L"Game controller";
        d.hardware=(unsigned(pad.HardwareVendorId())<<16)|pad.HardwareProductId();
        d.level=n;
    }catch(...){}
}

// Most computers only have their own battery. Asking for the list of interfaces is far cheaper than looking at each one.
static bool anyDeviceBattery() {
    GUID kind{0x72631e54,0x78a4,0x11d0,{0xbc,0xf7,0x00,0xaa,0x00,0xb7,0xb3,0x2a}};
    ULONG size=0;
    if(CM_Get_Device_Interface_List_SizeW(&size,&kind,nullptr,CM_GET_DEVICE_INTERFACE_LIST_PRESENT)!=CR_SUCCESS)return true;
    std::vector<wchar_t> list(size+2);
    if(CM_Get_Device_Interface_ListW(&kind,nullptr,list.data(),size,CM_GET_DEVICE_INTERFACE_LIST_PRESENT)!=CR_SUCCESS)return true;
    for(auto const* p=list.data();*p;p+=wcslen(p)+1)
        for(auto bus:{L"\\\\?\\usb",L"\\\\?\\hid",L"\\\\?\\bth"})if(!_wcsnicmp(p,bus,7))return true;
    return false;
}
static void powerBatteries(Devices& items) {
    if(!anyDeviceBattery())return;
    using Windows::Devices::Power::Battery;
    auto result=DeviceInformation::FindAllAsync(Battery::GetDeviceSelector(),
        {L"System.Devices.ContainerId",L"System.Devices.DeviceInstanceId"}).get();
    for(auto const& item:result)try{
        auto key=containerOf(item,false);
        if(key.empty()||!item.IsEnabled())continue;
        auto instance=lower(getProperty<hstring>(item,L"System.Devices.DeviceInstanceId",L"").c_str());
        // Skip the computer, firmware and virtual batteries. Bluetooth nodes
        // alone can survive disconnect and therefore require a live endpoint.
        bool usb=instance.starts_with(L"usb\\") || instance.starts_with(L"hid\\");
        if(!usb && !instance.starts_with(L"bth"))continue;
        auto battery=Battery::FromIdAsync(item.Id()).get();
        if(!battery)continue;
        auto level=powerLevel(battery.GetReport());
        if(level<0)continue;
        auto& d=items[key];
        d.charging=battery.GetReport().Status()==Windows::System::Power::BatteryStatus::Charging;
        d.name=cleanName(item.Name().c_str());
        d.level=level;
        d.enrichment=!instance.starts_with(L"usb\\");
    }catch(...){}
}

static bool shortUuid(BTH_LE_UUID id, USHORT assigned) {
    BTH_LE_UUID expected{};
    expected.IsShortUuid=TRUE;
    expected.Value.ShortUuid=assigned;
    return IsBthLEUuidMatch(id,expected);
}
static int batteryByte(const BYTE* bytes,size_t size) {
    return size==1 && bytes && *bytes<=100?*bytes:-1;
}
// A Battery Service may occur more than once. Keep physical cells separate,
// ordered by attribute handle. Do not assign left/right roles without evidence.
static std::map<USHORT,int> readGatt(HANDLE h) {
    std::map<USHORT,int> levels;
    USHORT n=0;
    if(BluetoothGATTGetServices(h,0,nullptr,&n,0)!=HRESULT_FROM_WIN32(ERROR_MORE_DATA) || !n || n>512)return levels;
    std::vector<BTH_LE_GATT_SERVICE> services(n);
    if(FAILED(BluetoothGATTGetServices(h,n,services.data(),&n,0))||n>services.size())return levels;
    services.resize(n);
    for(auto& s:services) {
        if(!shortUuid(s.ServiceUuid,0x180f))continue;
        USHORT count=0;
        if(BluetoothGATTGetCharacteristics(h,&s,0,nullptr,&count,0)!=HRESULT_FROM_WIN32(ERROR_MORE_DATA)
           || !count || count>128)continue;
        std::vector<BTH_LE_GATT_CHARACTERISTIC> chars(count);
        if(FAILED(BluetoothGATTGetCharacteristics(h,&s,count,chars.data(),&count,0))||count>chars.size())continue;
        chars.resize(count);
        for(auto& c:chars){
            if(!c.IsReadable||!shortUuid(c.CharacteristicUuid,0x2a19))continue;
            BTH_LE_GATT_CHARACTERISTIC_VALUE value{};
            USHORT needed=0;
            if(SUCCEEDED(BluetoothGATTGetCharacteristicValue(h,&c,sizeof(value),&value,&needed,
                    BLUETOOTH_GATT_FLAG_FORCE_READ_FROM_DEVICE))) {
                auto n=batteryByte(value.Data,value.DataSize);
                if(n>=0)levels[c.AttributeHandle]=n;
            }
        }
    }
    return levels;
}
struct GattCache {
    Tick lastTry=0;
    Tick session=0;
    std::map<USHORT, Reading> cells;
    void update(Tick now,std::map<USHORT,int> const& incoming) {
        lastTry=now;
        for(auto [slot,n]:incoming)if(n>=0&&n<=100)cells[slot]={n,now};
        std::erase_if(cells,[now](auto const& kv){return !recent(now,kv.second.when,180000);});
    }
};
static void bleBatteries(Devices& items) {
    static std::map<wstring,GattCache> cache;
    std::map<wstring,Tick> eligible;
    {
        std::lock_guard lock(stateLock);
        auto const& le=samples[LowEnergy];
        if(recent(sampleTime(),le.when,12000+slack()))
            for(auto const& [key,d]:le.items)if(d.paired)eligible[key]=d.session;
    }
    std::erase_if(cache,[&](auto const& row){
        auto match=eligible.find(row.first);
        return match==eligible.end()||row.second.session!=match->second;
    });
    if(eligible.empty())return;
    auto& cls=GUID_BLUETOOTHLE_DEVICE_INTERFACE;
    auto list=SetupDiGetClassDevsW(&cls,nullptr,nullptr,DIGCF_PRESENT|DIGCF_DEVICEINTERFACE);
    if(list==INVALID_HANDLE_VALUE)return;
    std::map<wstring,std::vector<wstring>> paths;
    SP_DEVICE_INTERFACE_DATA iface{sizeof(iface)};
    for(DWORD i=0;SetupDiEnumDeviceInterfaces(list,nullptr,&cls,i,&iface);++i){
        DWORD need=0;
        SP_DEVINFO_DATA node{sizeof(node)};
        SetupDiGetDeviceInterfaceDetailW(list,&iface,nullptr,0,&need,nullptr);
        if(!need||need>65536)continue;
        std::vector<BYTE> bytes(need);
        auto info=reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(bytes.data());
        info->cbSize=sizeof(*info);
        if(!SetupDiGetDeviceInterfaceDetailW(list,&iface,info,need,nullptr,&node))continue;
        auto id=containerKey(list,node);
        if(!eligible.contains(id))continue;
        paths[id].emplace_back(info->DevicePath);
    }
    SetupDiDestroyDeviceInfoList(list);
    for(auto const& [id,endpoints]:paths){
        auto& entry=cache[id];
        entry.session=eligible[id];
        if(!recent(sampleTime(),entry.lastTry,30000)){
            {
                std::lock_guard lock(stateLock);
                auto const& le=samples[LowEnergy];
                auto found=le.items.find(id);
                if(!recent(sampleTime(),le.when,12000+slack())||found==le.items.end()||
                   !found->second.paired||found->second.session!=entry.session)continue;
            }
            std::map<USHORT,int> results;
            for(auto const& path:endpoints){
                Handle h(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
                                     nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr));
                if(h.value==INVALID_HANDLE_VALUE)continue;
                results=readGatt(h);
                if(!results.empty())break;
            }
            entry.update(sampleTime(),results);
        }
        if(!entry.cells.empty()){
            auto& d=items[id];d.session=entry.session;
            for(auto const& [slot,r]:entry.cells)if(recent(sampleTime(),r.when,180000))d.cells.push_back(r);
        }
    }
}
