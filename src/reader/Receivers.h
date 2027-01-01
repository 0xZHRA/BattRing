// USB discovery is by physical Windows container. A receiver's protocol
// decides only how to ask for charge and radio-link status.
#include <hidpi.h>
#include <memory>
#include <cwctype>

struct Handle {
    HANDLE value;
    explicit Handle(HANDLE h):value(h){}
    ~Handle(){if (value && value!=INVALID_HANDLE_VALUE) CloseHandle(value);}
    Handle(Handle const&)=delete;
    Handle& operator=(Handle const&)=delete;
    operator HANDLE() const {return value;}
};

static DWORD finishIO(HANDLE file,OVERLAPPED& op,BOOL started,DWORD timeout,bool* reopen=nullptr) {
    if (!started && GetLastError()!=ERROR_IO_PENDING) {
        if(reopen) *reopen=true;
        return 0;
    }
    DWORD size=0;
    if (GetOverlappedResultEx(file,&op,&size,timeout,FALSE)) return size;
    DWORD failure=GetLastError();
    CancelIoEx(file,&op);
    // The read may have completed between the timeout and cancellation.
    if(GetOverlappedResult(file,&op,&size,TRUE))return size;
    if(reopen && (failure!=WAIT_TIMEOUT || GetLastError()!=ERROR_OPERATION_ABORTED)) *reopen=true;
    return 0;
}

#include "VendorReceivers.h"

struct UsbGroup {
    wstring name;
    bool audio=false, hid=false, radio=false;
    bool mouse=false, keyboard=false, headset=false, bluetooth=false, controller=false;
    unsigned hardware=0;
    int level=-1;
    wstring hyperPath, mousePath;
    std::vector<VendorInterface> vendors;
};

template<class T>
bool property(HDEVINFO set,SP_DEVINFO_DATA& node,DEVPROPKEY const& key,T& out) {
    DEVPROPTYPE type{};
    return SetupDiGetDevicePropertyW(set,&node,&key,&type,reinterpret_cast<BYTE*>(&out),sizeof(out),nullptr,0);
}
static wstring containerKey(HDEVINFO set,SP_DEVINFO_DATA& node) {
    GUID id{};
    if (!property(set,node,DEVPKEY_Device_ContainerId,id) || guid(id)==guid{}) return {};
    return safeContainer(guid(id));
}
static wstring lower(wstring name) {
    for (auto& ch:name) ch=towlower(ch);
    return name;
}
static bool wirelessName(wstring const& name) {
    auto s=lower(name);
    for (auto marker : {L"wireless",L"2.4g",L"2.4 g",L"dongle",L"receiver",L"cordless",L"lightspeed",L"2.4 ghz",L"2.4ghz",L"2,4g",L"unifying",L"hyperspeed",L"slipstream",L"bolt receiver",L"wire-free",L"لاسلكي"})
        if (s.find(marker)!=wstring::npos) return true;
    return false;
}

static void collectUsb(std::map<wstring,UsbGroup>& groups) {
    auto set=SetupDiGetClassDevsW(nullptr,L"USB",nullptr,DIGCF_PRESENT|DIGCF_ALLCLASSES);
    if (set==INVALID_HANDLE_VALUE) return;
    SP_DEVINFO_DATA node{sizeof(node)};
    for (DWORD n=0; SetupDiEnumDeviceInfo(set,n,&node); ++n) {
        auto key=containerKey(set,node);
        if (key.empty()) continue;
        auto& group=groups[key];
        wchar_t name[512]{}, role[128]{};
        if(group.name.empty() && property(set,node,DEVPKEY_Device_FriendlyName,name))
            group.name=cleanName(name);
        if (property(set,node,DEVPKEY_Device_BusReportedDeviceDesc,name) && *name &&
            (group.name.empty() || (!wirelessName(group.name) && wirelessName(name)))) group.name=cleanName(name);
        if (property(set,node,DEVPKEY_Device_Class,role)) {
            if (!_wcsicmp(role,L"MEDIA")) group.audio=true;
            if (!_wcsicmp(role,L"HIDClass")) group.hid=true;
            if (!_wcsicmp(role,L"Bluetooth") || !_wcsicmp(role,L"Net")) group.radio=true;
        }
        if(auto level=nodeBattery(set,node);level>=0)group.level=level;
    }
    SetupDiDestroyDeviceInfoList(set);
}

// Only read a standard Battery Strength feature if the descriptor explicitly
// declares a percentage range. Button/motion/keyboard reports are never read.
static USAGE batteryUsage(HIDP_VALUE_CAPS const& cap){
    USAGE usage=cap.UsagePage==6 ? 0x20 : cap.UsagePage==0x85 ? 0x64 : 0;
    if(!usage || cap.LogicalMin!=0 || cap.LogicalMax!=100 || !cap.IsAbsolute)return 0;
    if(cap.IsRange)return cap.Range.UsageMin<=usage && usage<=cap.Range.UsageMax ? usage : 0;
    return cap.NotRange.Usage==usage ? usage : 0;
}
static bool isolatedBatteryInput(HIDP_CAPS const& caps,HIDP_VALUE_CAPS const& cap){
    return !caps.NumberInputButtonCaps && caps.NumberInputValueCaps==1 &&
           caps.InputReportByteLength==2 && !cap.IsRange && cap.BitSize==8 &&
           cap.ReportCount==1 && batteryUsage(cap)!=0;
}
static int hidPercent(HANDLE handle,PHIDP_PREPARSED_DATA data,HIDP_CAPS const& caps,HIDP_REPORT_TYPE type) {
    bool input=type==HidP_Input;
    USHORT count=input?caps.NumberInputValueCaps:caps.NumberFeatureValueCaps;
    USHORT length=input?caps.InputReportByteLength:caps.FeatureReportByteLength;
    if(!count||!length||length>4096)return -1;
    if(input&&(count!=1||length!=2||caps.NumberInputButtonCaps))return -1;
    std::vector<HIDP_VALUE_CAPS> values(count);
    if (HidP_GetValueCaps(type,values.data(),&count,data)!=HIDP_STATUS_SUCCESS) return -1;
    for (unsigned i=0;i<count;++i) {
        auto const& cap=values[i];
        auto usage=batteryUsage(cap);
        if(!usage || (input&&!isolatedBatteryInput(caps,cap)))continue;
        std::vector<char> report(length);
        report.front()=char(cap.ReportID);
        auto read=input?HidD_GetInputReport:HidD_GetFeature;
        if (!read(handle,report.data(),DWORD(report.size()))) continue;
        ULONG percent=0;
        if (HidP_GetUsageValue(type,cap.UsagePage,cap.LinkCollection,usage,&percent,data,report.data(),
                               ULONG(report.size()))==HIDP_STATUS_SUCCESS && percent<=100) return int(percent);
    }
    return -1;
}

static void collectHid(std::map<wstring,UsbGroup>& groups) {
    GUID hid{};
    HidD_GetHidGuid(&hid);
    auto set=SetupDiGetClassDevsW(&hid,nullptr,nullptr,DIGCF_PRESENT|DIGCF_DEVICEINTERFACE);
    if (set==INVALID_HANDLE_VALUE) return;
    SP_DEVICE_INTERFACE_DATA iface{sizeof(iface)};
    for (DWORD n=0; SetupDiEnumDeviceInterfaces(set,nullptr,&hid,n,&iface); ++n) {
        SP_DEVINFO_DATA node{sizeof(node)};
        DWORD bytes=0;
        SetupDiGetDeviceInterfaceDetailW(set,&iface,nullptr,0,&bytes,nullptr);
        if (!bytes || bytes>65536) continue;
        std::vector<BYTE> buffer(bytes);
        auto detail=reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer.data());
        detail->cbSize=sizeof(*detail);
        if (!SetupDiGetDeviceInterfaceDetailW(set,&iface,detail,bytes,nullptr,&node)) continue;
        auto key=containerKey(set,node);
        auto it=groups.find(key);
        if (it==groups.end() || it->second.radio) continue;
        auto& group=it->second;
        auto path=detail->DevicePath;
        if(auto n=nodeBattery(set,node);n>=0)group.level=n;
        wchar_t label[512]{};
        if(group.name.empty() && property(set,node,DEVPKEY_Device_FriendlyName,label)) group.name=cleanName(label);
        Handle file(CreateFileW(path,0,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr));
        if (file.value==INVALID_HANDLE_VALUE) continue;
        if(group.name.empty() && HidD_GetProductString(file,label,sizeof(label)))group.name=cleanName(label);
        PHIDP_PREPARSED_DATA data=nullptr;
        if (!HidD_GetPreparsedData(file,&data)) continue;
        HIDP_CAPS caps{};
        HIDD_ATTRIBUTES hw{sizeof(hw)};
        if (HidP_GetCaps(data,&caps)==HIDP_STATUS_SUCCESS && HidD_GetAttributes(file,&hw)) {
            if(caps.UsagePage==1 && (caps.Usage==4 || caps.Usage==5 || caps.Usage==8)){
                group.controller=true;
                group.hardware=(unsigned(hw.VendorID)<<16)|hw.ProductID;
            }
            group.mouse |= caps.UsagePage==1 && caps.Usage==2;
            group.keyboard |= caps.UsagePage==1 && caps.Usage==6;
            group.headset |= caps.UsagePage==0x0b && caps.Usage==5;
            auto charge=hidPercent(file,data,caps,HidP_Feature);
            if(charge<0)charge=hidPercent(file,data,caps,HidP_Input);
            if(charge>=0)group.level=charge;
            // Vendor-specific GETs must only reach the matching status interface.
            if (!group.bluetooth && hw.VendorID==0x03f0 && (hw.ProductID==0x06be || hw.ProductID==0x02cc) &&
                caps.UsagePage==0x1c0 && caps.Usage==1 && caps.InputReportByteLength==64 &&
                caps.OutputReportByteLength==64) group.hyperPath=path;
            if (!group.bluetooth && hw.VendorID==0x1d57 && hw.ProductID==0xfa60 && caps.UsagePage==10 &&
                caps.InputReportByteLength==5 && !caps.OutputReportByteLength && !caps.FeatureReportByteLength)
                group.mousePath=path;
            if(!group.bluetooth)
                if(auto vendor=vendorFor(hw.VendorID,hw.ProductID,caps);
                   vendor==Vendor::Kysona||(vendorReceivers&&vendor!=Vendor::None)) {
                    group.vendors.push_back({vendor,hw.ProductID,path});
                    if(vendor==Vendor::Kysona)group.name=L"Kysona M600";
                }
        }
        HidD_FreePreparsedData(data);
    }
    SetupDiDestroyDeviceInfoList(set);
}

// Cloud III S dongle GET reports, per the public Cloud3S protocol.
// A plugged-in USB audio endpoint alone doesn't establish a radio link.
static int readCloudStatus(HANDLE file,BYTE opcode) {
    if (opcode!=2 && opcode!=6) return -1;
    BYTE get[64]={12,2,3,1,0,opcode};
    Handle done(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    if (!done.value) return -1;
    OVERLAPPED op{};
    op.hEvent=done;
    if (finishIO(file,op,WriteFile(file,get,64,nullptr,&op),400)!=64) return -1;
    for (int i=0;i<4;++i) {
        BYTE reply[64]{};
        op={};
        op.hEvent=done;
        DWORD count=finishIO(file,op,ReadFile(file,reply,64,nullptr,&op),350);
        if (!count) return -1;
        if (count>=7 && !memcmp(get,reply,6)) return reply[6];
    }
    return -1;
}

struct UsbState {
    Reading last;
    Tick lastSignal=0;
    bool linked=false,known=false;
    Tick linkObserved=0;
    bool confirmedOffline(Tick now) const {
        return known && !linked && recent(now,linkObserved,30000);
    }
    int previous=-1;
    std::unique_ptr<Handle> stream;
    wstring streamPath;

    void clearStream() {
        stream.reset();
        streamPath.clear();
        known=linked=false;
        previous=-1;
        lastSignal=0;
        last={};
    }
    void observeHeadset(int link,int percent) {
        if(link<0)return;
        known=true;
        linkObserved=sampleTime();
        linked=link==2;
        if (!linked) {last={};return;}
        // A missing battery sample carries no connection state of its own.
        last.report(percent);
    }
    void observeMouse(const BYTE* report, DWORD count) {
        if (count!=5 || report[0]!=3 || report[2]!=0x40 || report[1]!=0x10) return;
        auto now=sampleTime();
        if (report[3]==1 && report[4]<=10 && previous==report[4] && now<lastSignal+7500)
            last.report(10*report[4]);
        previous=report[3]==1 && report[4]<=10 ? report[4] : -1;
        lastSignal=now;
        known=linked=true;
    }
    void checkMousePath(const wstring& path) {
        if(!streamPath.empty() && path!=streamPath) clearStream();
    }

    void pollHeadset(wstring const& path) {
        Handle file(CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
                                nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr));
        if (file.value==INVALID_HANDLE_VALUE) return;
        int link=readCloudStatus(file,2);
        if(link!=2){observeHeadset(link,-1);return;}
        Sleep(20);
        observeHeadset(link,readCloudStatus(file,6));
    }

    void pollMouse(wstring const& path) {
        checkMousePath(path);
        if (!stream) {
            HANDLE file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
                                    nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
            if (file==INVALID_HANDLE_VALUE) return;
            stream=std::make_unique<Handle>(file);
            streamPath=path;
        }
        Handle done(CreateEventW(nullptr,TRUE,FALSE,nullptr));
        if (!done.value) return;
        for(int i=0;i<8;++i) {
            BYTE report[5]{};
            OVERLAPPED op{};
            op.hEvent=done;
            bool reopen=false;
            auto count=finishIO(*stream,op,ReadFile(*stream,report,5,nullptr,&op),15,&reopen);
            if(reopen){clearStream();return;}
            if (!count) break;
            observeMouse(report,count);
        }
        if(lastSignal && sampleTime()>lastSignal+45000) {
            // A quiet mouse may be asleep. Keep the receiver with a stale label.
            previous=-1;
        }
    }
};

static std::atomic<bool> receiverNeedsPolling=false; // these receivers send their level instead of being asked

static void addReceivers(std::map<wstring,Device>& devices) {
    static std::map<wstring,UsbState> states;
    std::map<wstring,UsbGroup> groups;
    collectUsb(groups);
    // Standard percentage features also exist on Bluetooth HID children.
    // Only Windows-connected Bluetooth containers can join this pass.
    for(auto const& [key,name]:bluetoothContainers()){
        if(groups.contains(key))continue;
        auto& group=groups[key];
        group.name=name;
        group.bluetooth=true;
    }
    collectHid(groups);
    std::erase_if(states,[&](auto const& item){return !groups.contains(item.first);});
    receiverNeedsPolling=std::any_of(groups.begin(),groups.end(),[](auto const& row){
        return !row.second.hyperPath.empty()||!row.second.mousePath.empty()||
               std::any_of(row.second.vendors.begin(),row.second.vendors.end(),[](auto const& v){return v.vendor==Vendor::Kysona;});});
    for (auto const& [key,g]:groups) {
        if(g.radio)continue;
        if(g.bluetooth){
            if(g.level>=0||g.controller||g.mouse||g.keyboard||g.headset) {
                auto& item=devices[key];
                item.enrichment=true;item.name=g.name;item.level=g.level;item.hardware=g.hardware;
                item.kind=g.headset?L'H':g.mouse?L'M':g.keyboard?L'K':L'B';
            }
            continue;
        }
        bool answered=false;
        const bool hasKysona=std::any_of(g.vendors.begin(),g.vendors.end(),[](auto const& v){return v.vendor==Vendor::Kysona;});
        for(auto const& i:g.vendors)for(auto const& r:vendorBatteries(i)) {
            // A Logitech receiver can serve six devices. They need rows of their own.
            auto& d=devices[r.index?key+L"/"+std::to_wstring(r.index):key];
            d.name=!r.name.empty()?cleanName(r.name):!g.name.empty()?g.name:L"Wireless device";
            d.kind=g.audio||g.headset?L'H':g.keyboard&&!g.mouse?L'K':L'M';
            d.level=r.level;d.charging=r.charging;
            if(i.vendor==Vendor::Kysona)states[key].last.report(r.level);
            answered=true;
        }
        if(answered)continue;
        bool wireless=(g.audio || g.hid || g.headset || g.mouse || g.keyboard) && wirelessName(g.name);
        if (!wireless && !hasKysona && g.level<0 && g.hyperPath.empty() && g.mousePath.empty()) {
            // A Windows battery child can identify a USB peripheral even
            // without a wireless marketing name. Hide this marker on its own.
            auto& marker=devices[key];marker.hardware=g.hardware;
            marker.name=g.name;marker.matchOnly=true;
            continue;
        }
        auto& state=states[key];
        state.checkMousePath(g.mousePath);
        if (!g.hyperPath.empty()) state.pollHeadset(g.hyperPath);
        if (!g.mousePath.empty()) state.pollMouse(g.mousePath);
        if (state.confirmedOffline(sampleTime())) {devices[key].knownOffline=true;continue;}
        auto& d=devices[key];
        d.kind=g.audio || g.headset ? L'H' : g.mouse ? L'M' : g.keyboard ? L'K' : L'B';
        d.hardware=g.hardware;
        d.name=!g.name.empty()?g.name:!g.hyperPath.empty()?L"HyperX headset":!g.mousePath.empty()?L"Attack Shark receiver":
               g.controller?L"Game controller":g.keyboard?L"Keyboard":g.mouse?L"Mouse":g.audio?L"Audio device":L"USB device";
        d.receiverOnly=(wireless||hasKysona) && g.level<0 && g.hyperPath.empty() && g.mousePath.empty() && state.last.value<0;
        if (g.level>=0) d.level=g.level;
        if (!g.mousePath.empty() && state.lastSignal) d.name=sampleTime()>state.lastSignal+45000 ? L"Attack Shark receiver" : L"Attack Shark";
        if (state.last.value>=0) d.reported=state.last;
    }
}
