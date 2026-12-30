// Reads every wireless battery source, merges them by device and publishes one list. Local only.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <unknwn.h>
#include <propsys.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#include <initguid.h>
#include <devpkey.h>
#include <hidsdi.h>
#include <bluetoothapis.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Storage.Streams.h>
#include <algorithm>
#include <array>
#include <map>
#include <mutex>
#include <vector>
#include <string>
#include <thread>
#include <atomic>
#include <condition_variable>
#include "Reader.h"
#include "Log.h"

using namespace winrt;
using namespace Windows::Devices::Bluetooth;
using namespace Windows::Devices::Bluetooth::Advertisement;
using namespace Windows::Devices::Enumeration;
using namespace std::literals;
using std::wstring;
using Tick = ULONGLONG;
constexpr wchar_t stateKey[] = L"Software\\BattRing\\Session";
constexpr wchar_t wirelessBattery[] = L"System.Devices.BatteryLife";
constexpr wchar_t aepContainer[] = L"System.Devices.Aep.ContainerId";
constexpr DEVPROPKEY bluetoothLevel = {{0x104ea319,0x6ee2,0x4701,{0xbd,0x47,0x8d,0xdb,0xf4,0x25,0xbb,0xe5}},2};

#ifdef BATTERY_FIXTURES
static Tick testTime=100000;
static Tick sampleTime(){return testTime;}
#else
static Tick sampleTime(){return GetTickCount64();}
#endif

struct Reading {
    int value = -1;
    Tick when = 0;
    void report(int percent) {
        if (percent >= 0 && percent <= 100) {
            value = percent;
            when = sampleTime();
        }
    }
    wstring text(Tick now, Tick freshFor) const {
        if (value < 0) return L"Battery unavailable";
        return (now > when + freshFor ? L"Last reported "s : L""s) + std::to_wstring(value) + L"%";
    }
};

struct Device {
    wstring name;
    unsigned pid = 0;
    int level = -1;
    wchar_t kind = L'B';
    Reading reported;
    Tick levelTime=0;
    bool knownOffline=false;
    bool paired=false,enrichment=false,matchOnly=false,receiverOnly=false;
    unsigned hardware=0;
    Tick session=0;
    std::vector<Reading> cells;
    wstring chargeBand;
    Tick bandTime=0;
    bool charging=false;
};
struct Pods {
    Reading left, right, box;
    unsigned model=0;
    bool caseMissing=false;
    uint64_t source = 0;
    Tick seen = 0;
    BYTE previousStatus = 0;
    BYTE charging = 0;  // 1 left, 2 right, 4 case
};
std::mutex stateLock;
std::map<wstring, Device> connected;
std::map<wstring, Pods> headsets;
struct RecentPair {
    wstring id,name;
    Tick lost=0;
};
std::map<unsigned,RecentPair> recentPairs;
// Short-lived exclusion only. An old pair may keep advertising after a
// different pair of the same model takes over the Windows audio connection.
struct SourceOwner { wstring id; Tick when; };
static std::map<std::pair<unsigned,uint64_t>,SourceOwner> sourceOwners;
using Devices=std::map<wstring,Device>;
struct Samples {Devices items;Tick when=0;};
enum Source {Classic,LowEnergy,WindowsLevel,Usb,Gatt,Game,Slots,Power,SourceCount};
std::array<Samples,SourceCount> samples;
static bool recent(Tick now, Tick when, Tick limit) {return when&&now>=when&&now-when<=limit;}
// Readings may be this much older while the reader deliberately works slower.
constexpr Tick normalPace=25000,savingPace=55000;
static std::atomic<Tick> pace=0,paceBefore=0,paceChanged=0;
static Tick slack() {
    const Tick now=pace;
    return recent(sampleTime(),paceChanged,20000)?std::max<Tick>(now,paceBefore):now;
}

// Wakes the publisher when something may have changed, so new levels show at once and it can rest in between.
static std::mutex newsLock;
static std::condition_variable newsSignal;
static unsigned newsCount=0;
static void news() {
    { std::lock_guard lock(newsLock); ++newsCount; }
    newsSignal.notify_one();
}

// Changes when a Bluetooth device connects or disconnects. Only asks the radio driver, so it is cheap.
[[maybe_unused]] static uint64_t connectedDevices() {
    BLUETOOTH_DEVICE_SEARCH_PARAMS search{sizeof(search)};
    search.fReturnConnected=TRUE;
    BLUETOOTH_DEVICE_INFO device{};
    device.dwSize=sizeof(device);
    uint64_t all=0;
    if(const auto found=BluetoothFindFirstDevice(&search,&device)) {
        do all+=device.fConnected?(device.Address.ullLong|1)*1099511628211ull:0; while(BluetoothFindNextDevice(found,&device));
        BluetoothFindDeviceClose(found);
    }
    return all;
}

// Sources look again at once when devices come or go.
static std::mutex wakeLock;
static std::condition_variable wakeSignal;
static unsigned wakeCount=0;
static std::atomic<Tick> wokenAt=0;

// True if Windows has any device of this kind right now. Far cheaper than searching for them.
[[maybe_unused]] static bool anyPresent(PCWSTR bus) {
    const ULONG filter=CM_GETIDLIST_FILTER_ENUMERATOR|CM_GETIDLIST_FILTER_PRESENT;
    ULONG size=0;
    if(CM_Get_Device_ID_List_SizeW(&size,bus,filter)!=CR_SUCCESS)return true;
    std::vector<wchar_t> list(size+1);
    return CM_Get_Device_ID_ListW(bus,list.data(),size,filter)!=CR_SUCCESS||list[0];
}

wstring cleanName(wstring name) {
    for (auto& c : name)
        if (c < 32 || c == L'|' || (c >= 0x2028 && c <= 0x202e) || (c>=0x2066 && c<=0x2069)) c = L' ';
    if (name.size() > 120) name.resize(120);
    if (!name.empty() && name.back()>=0xd800 && name.back()<=0xdbff)name.pop_back();
    if(name.find_first_not_of(L" ")==wstring::npos)return {};
    return name;
}

static wstring safeContainer(guid id){
    // Computer container, shared by numerous internal hardware and software nodes.
    static constexpr guid local{0,0,0,{0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff}};
    return id==guid{}||id==local ? L"" : wstring(to_hstring(id));
}
static std::map<wstring,wstring> bluetoothContainers(){
    std::lock_guard lock(stateLock);
    std::map<wstring,wstring> names;
    for(auto src:{Classic,LowEnergy})if(recent(sampleTime(),samples[src].when,30000+slack()))
        for(auto const& [id,d]:samples[src].items)names[id]=d.name;
    return names;
}
static int nodeBattery(HDEVINFO set,SP_DEVINFO_DATA& node) {
    static const auto life=[]{
        PROPERTYKEY prop{};
        PSGetPropertyKeyFromName(wirelessBattery,&prop);
        return DEVPROPKEY{prop.fmtid,prop.pid};
    }();
    for(auto const& key:{bluetoothLevel,life}){
        DWORD val=0;
        DEVPROPTYPE type{};
        if(!key.pid||!SetupDiGetDevicePropertyW(set,&node,&key,&type,
           reinterpret_cast<BYTE*>(&val),sizeof(val),nullptr,0))continue;
        if((type==DEVPROP_TYPE_BYTE||type==DEVPROP_TYPE_UINT16||type==DEVPROP_TYPE_UINT32||
            type==DEVPROP_TYPE_INT32)&&val<=100)return int(val);
    }
    return -1;
}
#include "Receivers.h"

template<class T> T getProperty(DeviceInformation const& item, wchar_t const* key, T fallback) {
    auto value = item.Properties().TryLookup(key);
    return value ? unbox_value_or<T>(value, fallback) : fallback;
}
static wstring parseContainer(wstring s) {
    if(s.size()==36)s=L"{"+s+L"}";
    if(s.size()!=38||s.front()!=L'{'||s.back()!=L'}')return {};
    GUID id{};
    return SUCCEEDED(CLSIDFromString(s.c_str(),&id))?safeContainer(guid(id)):L"";
}
static wstring containerOf(DeviceInformation const& item,bool endpoint){
    auto prop=endpoint?aepContainer:L"System.Devices.ContainerId";
    auto key=safeContainer(getProperty<guid>(item,prop,{}));
    if(key.empty())key=parseContainer(getProperty<hstring>(item,prop,L"").c_str());
    if(key.empty()&&endpoint){
        key=safeContainer(getProperty<guid>(item,L"System.Devices.ContainerId",{}));
        if(key.empty())key=parseContainer(getProperty<hstring>(item,L"System.Devices.ContainerId",L"").c_str());
    }
    if(key.empty() && item.Kind()==DeviceInformationKind::DeviceContainer)key=parseContainer(item.Id().c_str());
    return key;
}
#include "StandardBatteries.h"
#include "LastLevels.h"
int getLevel(DeviceInformation const& item) {
    auto val = item.Properties().TryLookup(wirelessBattery);
    if (!val) return -1;
    unsigned n = unbox_value_or<uint8_t>(val, 255);
    if (n > 100) n = unbox_value_or<uint16_t>(val, 255);
    if (n > 100) n = unbox_value_or<uint32_t>(val, 255);
    if (n > 100) n = unbox_value_or<int32_t>(val, 255);
    return n <= 100 ? int(n) : -1;
}

struct Node { int level=-1; unsigned pid=0; };
using Nodes=std::map<wstring,Node>;
static void readNodes(Nodes& nodes, wchar_t const* bus) {
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, bus, nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) return;
    SP_DEVINFO_DATA node{sizeof(node)};
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &node); ++i) {
        GUID container{};
        DEVPROPTYPE type{};
        if (!SetupDiGetDevicePropertyW(set,&node,&DEVPKEY_Device_ContainerId,&type,
              reinterpret_cast<BYTE*>(&container),sizeof(container),nullptr,0)) continue;
        auto id=safeContainer(guid(container));
        if (id.empty()) continue;
        auto& found=nodes[id];
        if(auto n=nodeBattery(set,node);n>=0)found.level=n;
        wchar_t instance[MAX_DEVICE_ID_LEN]{};
        if (SetupDiGetDeviceInstanceIdW(set,&node,instance,MAX_DEVICE_ID_LEN,nullptr)) {
            auto p = wcsstr(instance,L"_VID&0001004C_PID&");
            if (p) found.pid = wcstoul(p + wcslen(L"_VID&0001004C_PID&"),nullptr,16);
        }
    }
    SetupDiDestroyDeviceInfoList(set);
}
// Windows may put the battery property on an audio service node instead
// of the connected Bluetooth endpoint. Join by container, never by name.
// Bluetooth Classic and Low Energy need the same nodes at the same time, so they share one scan.
[[maybe_unused]] static void joinNodes(Devices& devices) {
    static std::mutex guard;
    static Nodes nodes;
    static Tick when=0;
    std::lock_guard lock(guard);
    if(!recent(sampleTime(),when,1500)) {
        nodes.clear();
        for(auto bus:{L"BTHENUM",L"BTHLE",L"BTHLEDEVICE",L"HID"})readNodes(nodes,bus);
        when=sampleTime();
    }
    for(auto& [id,d]:devices)if(auto it=nodes.find(id);it!=nodes.end()) {
        if(it->second.level>=0)d.level=it->second.level;
        if(it->second.pid)d.pid=it->second.pid;
    }
}

// Each successful source refresh replaces only its own rows. A temporarily
// unavailable source ages out without suppressing other connection types.
static void mergeSources(Tick now) {
    std::erase_if(sourceOwners,[&](auto const& row){return !recent(now,row.second.when,60000);});
    Devices devices;
    auto fresh=[&](Source src){return recent(now,samples[src].when,30000+slack());};
    auto active=[&](Source src,wstring const& id){return fresh(src)&&samples[src].items.contains(id);};
    auto bluetooth=[&](wstring const& id){return active(Classic,id)||active(LowEnergy,id);};
    auto apply=[&](Device& out,Device const& item,Tick when) {
        if(!item.name.empty() && (out.name.empty() || (item.kind!=L'B'&&!item.enrichment)))out.name=item.name;
        if(item.pid)out.pid=item.pid;
        if(item.kind!=L'B')out.kind=item.kind;
        Tick at=item.levelTime?item.levelTime:when;
        if(item.level>=0 && item.level<=100 && at>=out.levelTime){
            out.level=item.level;out.levelTime=at;
        }
        if(!item.chargeBand.empty()) {
            out.chargeBand=item.chargeBand;
            out.bandTime=item.bandTime;
        }
        if(item.reported.value>=0)out.reported=item.reported;
        if(item.hardware)out.hardware=item.hardware;
        if(item.receiverOnly)out.receiverOnly=true;
        if(item.charging)out.charging=true;
    };
    for(auto src:{Classic,LowEnergy,WindowsLevel,Usb,Slots,Power}){
        if(!fresh(src))continue;
        for(auto const& [id,item]:samples[src].items) {
            if(item.knownOffline||item.matchOnly)continue;
            const bool actualUsb=active(Usb,id)&&!samples[Usb].items.at(id).enrichment;
            if(item.enrichment && !bluetooth(id) && !(src==Power&&actualUsb))continue;
            if(src==Power&&actualUsb&&devices[id].name.empty())
                devices[id].name=samples[Usb].items.at(id).name;
            apply(devices[id],item,samples[src].when);
        }
    }
    if(fresh(Game)){
        std::map<unsigned,std::vector<wstring>> containers;
        std::map<unsigned,int> counts;
        if(fresh(Usb))for(auto const& [id,item]:samples[Usb].items)
            if(item.hardware && (!item.enrichment||bluetooth(id)))containers[item.hardware].push_back(id);
        for(auto const& [id,pad]:samples[Game].items)++counts[pad.hardware];
        for(auto const& [id,pad]:samples[Game].items) {
            auto const& match=containers[pad.hardware];
            // Never transfer a percentage between two controllers of the same model.
            if(pad.hardware && counts[pad.hardware]==1 && match.size()==1){
                auto& d=devices[match.front()];
                if(d.name.empty())d.name=samples[Usb].items.at(match.front()).name;
                apply(d,pad,samples[Game].when);
                d.receiverOnly=false;
            }else {
                apply(devices[id],pad,samples[Game].when);
            }
        }
    }
    if(fresh(Gatt)&&fresh(LowEnergy))for(auto const& [id,d]:samples[Gatt].items) {
        auto le=samples[LowEnergy].items.find(id);
        if(le!=samples[LowEnergy].items.end()&&le->second.paired && d.session &&
           le->second.session==d.session && devices.contains(id))devices[id].cells=d.cells;
    }
    if(fresh(Usb))for(auto const& [id,d]:samples[Usb].items)
        if(d.knownOffline)devices.erase(id);
    for(auto& [id,d]:devices)if(d.name.empty())d.name=bluetooth(id)?L"Bluetooth device":L"Battery device";
    // Keep only the last unambiguous audio connection for a model.
    for(auto& [pid,entry]:recentPairs) {
        auto match=devices.find(entry.id);
        if((match==devices.end() || match->second.pid!=pid) && !entry.lost){
            entry.lost=now;
            auto hit=headsets.find(entry.id);
            if(hit!=headsets.end() && hit->second.model==pid){
                // Keep the advertising source for the short case-only grace.
                hit->second.left={};hit->second.right={};hit->second.caseMissing=true;
            }
        }
    }
    std::map<unsigned,int> counts;
    for(auto const& [key,d]:devices)if(d.pid) {
        auto old=recentPairs.find(d.pid);
        if(old!=recentPairs.end() && old->second.lost && old->second.id==key)
            headsets.erase(key); // Reconnection cannot rejuvenate a past sample.
        if(++counts[d.pid]==1)recentPairs[d.pid]={key,d.name,0};
        else recentPairs.erase(d.pid);
    }
    std::erase_if(recentPairs,[&](auto const& pair){
        return pair.second.lost && !recent(now,pair.second.lost,30000);
    });
    std::erase_if(headsets,[&](auto const& pair){
        if(auto active=devices.find(pair.first);active!=devices.end())
            return active->second.pid!=pair.second.model;
        for(auto const& [pid,entry]:recentPairs)if(entry.id==pair.first)return false;
        return true;
    });
    connected.swap(devices);
}
#include "Containers.h"

template<class Poll,class Pause>
static std::array<std::thread,SourceCount> sourceWorkers(Poll poll, Pause pause) {
    std::array<std::thread,SourceCount> threads;
    try {
        for(auto source:{Classic,LowEnergy,WindowsLevel,Usb,Gatt,Game,Slots,Power}) {
            threads[source]=std::thread([=]{
                do {
                    try {poll(source);} catch(...) {}
                } while(pause(source));
            });
        }
    } catch(...) {
        for(auto& thread:threads)if(thread.joinable())thread.detach();
        throw;
    }
    return threads;
}
// A source that found no level can be left alone for a while: what it looks at only changes when a device comes or goes.
static bool nothingToWatch(Devices const& items) {
    return std::none_of(items.begin(),items.end(),[](auto const& row){
        auto const& d=row.second;
        return d.level>=0||d.reported.value>=0||!d.chargeBand.empty()||!d.cells.empty()||d.knownOffline;});
}
// Whether the last result can stand for this pass too. A new device may report its level late, so not right after one came.
[[maybe_unused]] static bool stillTrue(Source source) {
    static std::array<std::pair<Tick,uint64_t>,SourceCount> looked;
    auto& [when,links]=looked[source];
    const Tick now=sampleTime();
    // Finding Bluetooth Classic devices is slow, but asking the radio whether they are still the same ones is not.
    const uint64_t current=source==Classic?connectedDevices():0;
    std::lock_guard lock(stateLock);
    auto& last=samples[source];
    const bool calm=when&&last.when&&links==current&&!recent(now,wokenAt,90000)&&recent(now,when,90000);
    // The level that Windows has for AirPods is never needed, because they report better ones themselves.
    const bool podsOnly=std::all_of(last.items.begin(),last.items.end(),[](auto const& row){return row.second.pid>>8==0x20;});
    if(calm&&(source==Classic?podsOnly:source!=Gatt&&!(source==Usb&&receiverNeedsPolling)&&nothingToWatch(last.items)&&
              (source!=LowEnergy||last.items.empty()))) {
        last.when=now;
        return true;
    }
    when=now;
    links=current;
    return false;
}
[[maybe_unused]] static void scanSource(Source source) {
    if(stillTrue(source))return;
    Devices devices;
    if(source==LowEnergy&&!anyPresent(L"BTHLE")) {
        // Nothing with Bluetooth Low Energy is paired.
    }else if(source==Classic || source==LowEnergy){
        auto status=BluetoothConnectionStatus::Connected;
        auto query=source==Classic ? BluetoothDevice::GetDeviceSelectorFromConnectionStatus(status)
                                   : BluetoothLEDevice::GetDeviceSelectorFromConnectionStatus(status);
        for (auto const& item : DeviceInformation::FindAllAsync(query,{aepContainer,wirelessBattery,L"System.Devices.ContainerId"}).get()) {
            auto id=containerOf(item,true);
            if(id.empty() && !item.Id().empty())id=L"endpoint:"+wstring(item.Id());
            if(id.empty())continue;
            auto& d=devices[id];
            if(source==LowEnergy)try{d.paired=item.Pairing().IsPaired();}catch(...){}
            d.name = cleanName(item.Name().c_str());
            if (auto level = getLevel(item); level >= 0) d.level = level;
        }
        if(!devices.empty())joinNodes(devices);
    }else if(source==WindowsLevel)containerBatteries(devices);
    else if(source==Game)gameBatteries(devices);
    else if(source==Slots)slotBatteries(devices);
    else if(source==Power)powerBatteries(devices);
    else if(source==Gatt)bleBatteries(devices);
    else addReceivers(devices);
    std::lock_guard lock(stateLock);
    auto now=sampleTime();
    if(source==LowEnergy)for(auto& [id,d]:devices){
        auto const& old=samples[source];
        auto it=old.items.find(id);
        d.session=recent(now,old.when,30000+slack())&&it!=old.items.end()&&d.paired==it->second.paired ?
                 it->second.session : now;
    }
    samples[source]={std::move(devices),now};
    news();
}

// AirPods repeat their levels several times a second, but levels change every few minutes. So listen until each pair has
// been heard, rest, and listen again. After a change, or while a pair is leaving, more news is likely: keep listening.
static Tick podsChanged=0;
static Tick podsRest() {return pace>=savingPace?45000:20000;}
static bool shouldListen(Tick now) {
    if(pace>=120000)return false;
    if(std::any_of(recentPairs.begin(),recentPairs.end(),[](auto const& row){return row.second.lost!=0;}))return true;
    bool any=false,unheard=false;
    for(auto const& [id,d]:connected)if(d.pid>>8==0x20) {
        any=true;
        auto it=headsets.find(id);
        unheard|=it==headsets.end()||!recent(now,it->second.seen,podsRest());
    }
    return any&&(unheard||recent(now,podsChanged,10000));
}

void processPods(unsigned pid,uint64_t source,BYTE status,BYTE levels,BYTE flags) {
    std::lock_guard lock(stateLock);
    wstring key;
    for (auto const& [id,d] : connected) {
        if (d.pid!=pid) continue;
        if (!key.empty()) return; // More than one connected pair of this model.
        key=id;
    }
    auto now=sampleTime();
    bool active=!key.empty();
    if (!active) {
        auto recent=recentPairs.find(pid);
        if (recent==recentPairs.end()) return;
        auto const& entry=recent->second;
        if(!::recent(now,entry.lost,30000))return;
        key=entry.id;
        auto old=headsets.find(key);
        // A charging case can report just after Windows closes the audio link.
        if (connected.contains(key) || old==headsets.end() || old->second.model!=pid || !source || old->second.source!=source) return;
        reportCase(old->second,key,pid,(flags&15)*10);
        return;
    }
    if(!source)return;
    auto owner=sourceOwners.find({pid,source});
    if(owner!=sourceOwners.end() && owner->second.id!=key && recent(now,owner->second.when,60000))return;
    if((levels>>4)>10 && (levels&15)>10 && (flags&15)>10){
        auto it=headsets.find(key);
        if(it!=headsets.end()&&it->second.source==source){
            it->second.caseMissing=true;
            it->second.left.when=it->second.right.when=0;
        }
        return;
    }
    auto& p=headsets[key];
    // The first level belongs to the left AirPod unless this bit says they are swapped.
    const bool swapped=(status&0x20)!=0;
    int left=(swapped ? levels&15 : levels>>4)*10;
    int right=(swapped ? levels>>4 : levels&15)*10;
    int box=(flags&15)*10;
    if (source!=p.source && p.seen && now<p.seen+5000)return;
    // A changed Bluetooth address may belong to another pair. Do not
    // combine partial readings from different advertising sources.
    if(owner==sourceOwners.end()&&sourceOwners.size()>=128)return;
    sourceOwners[{pid,source}]={key,now};
    if (source!=p.source) p=Pods{};
    const auto shown=[&p]{return std::array{p.left.value,p.right.value,p.box.value,int(p.left.when!=0),int(p.right.when!=0),int(p.caseMissing),int(p.charging)};};
    const auto before=shown();
    const Tick previouslySeen=p.seen;
    p.model=pid;
    p.source=source;
    p.seen=now;
    p.previousStatus=status;
    // The low bit belongs to the low half of the levels, the next one to the high half.
    p.charging=BYTE((flags&(swapped?0x10:0x20)?1:0)|(flags&(swapped?0x20:0x10)?2:0)|(flags&0x40?4:0));
    auto base=historyIdentity(key,pid);
    reportEar(p.left,sideKey(base,true),left);
    reportEar(p.right,sideKey(base,false),right);
    reportCase(p,key,pid,box);
    const bool changed=shown()!=before;
    if(changed)podsChanged=now;
    if(changed||!recent(now,previouslySeen,podsRest()))news(); // the listener can rest now
}

void receive(BluetoothLEAdvertisementReceivedEventArgs const& event) {
    for (auto data : event.Advertisement().ManufacturerData()) {
        if (data.CompanyId()!=76 || data.Data().Length()<8) continue;
        std::vector<uint8_t> bytes(data.Data().Length());
        Windows::Storage::Streams::DataReader::FromBuffer(data.Data()).ReadBytes(bytes);
        // Walk all Apple continuation records, including shorter proximity frames.
        for (size_t i=0;i+2<=bytes.size();) {
            auto b=bytes.data()+i;
            size_t end=i+2+b[1];
            if (end>bytes.size()) break;
            if (b[0]==7 && b[1]>=7 && b[2]==1 && b[4]==0x20)
                processPods(b[3]|(b[4]<<8), event.BluetoothAddress(), b[5],b[6],b[7]);
            i=end;
        }
    }
}

// Tells devices apart even if they share a name or get a new one, without publishing their Bluetooth address.
static wstring publicId(wstring const& id) {
    uint64_t hash=14695981039346656037ull;
    for(wchar_t c:id)hash=(hash^c)*1099511628211ull;
    wchar_t text[17];
    for(int i=0;i<16;++i)text[i]=L"0123456789abcdef"[hash>>(60-4*i)&15];
    return {text,12};
}
static bool airPods(unsigned pid) {
    for(unsigned known:{0x2002,0x200f,0x200e,0x2013,0x2014,0x2019,0x201b,0x2024})if(pid==known)return true;
    return false;
}

wstring snapshot() {
    std::lock_guard lock(stateLock);
    Tick now = sampleTime();
    std::vector<std::pair<int,wstring>> output;
    auto add=[&](int priority,wchar_t kind,wstring name,wstring status,wstring id,wstring charging=L""){
        output.emplace_back(priority,wstring(1,kind)+L"\t"+cleanName(name)+L"\t"+status+L"\t"+id+L"\t"+charging+L"\n");
    };
    auto podsCharging=[&](Pods const& p) {
        wstring s;
        if(p.left.when&&p.charging&1)s+=L'L';
        if(p.right.when&&p.charging&2)s+=L'R';
        if(!p.caseMissing&&p.box.when&&p.charging&4)s+=L'C';
        return s;
    };
    mergeSources(now);
    for (auto const& [id,d] : connected) {
        auto hit=headsets.find(id);
        auto kind=d.kind;
        if(airPods(d.pid) || (d.pid && lower(d.name).find(L"airpods")!=wstring::npos))kind=L'A';
        wstring displayName=d.name,rowId=publicId(id);
        const wstring power=d.charging?L"+":L"";
        if(d.pid) {
            auto base=historyIdentity(id,d.pid);
            const int savedL=previousLevel(sideKey(base,true));
            const int savedR=previousLevel(sideKey(base,false));
            const int savedBox=previousLevel(base);
            const Pods empty{};
            auto const& p=(hit!=headsets.end()&&hit->second.model==d.pid)?hit->second:empty;
            auto boxLabel=caseText(p,savedBox,now);
            auto last=std::max(p.left.when,p.right.when);
            bool noAggregate=d.level<0 && d.cells.empty() && d.reported.value<0;
            // A saved earbud percentage belongs to a specific side. A Windows
            // aggregate cannot replace it or be attributed to the other ear.
            bool useParts=savedL>=0 || savedR>=0 ||
                (last && (recent(now,last,30000+slack()) || (d.levelTime<=last&&d.cells.empty()))) ||
                (noAggregate && (p.left.value>=0 || p.right.value>=0 || savedBox>=0 || p.box.value>=0));
            if(useParts) {
                add(0,L'A',d.name,L"L "+earText(p.left,savedL,now)+L"    R "+earText(p.right,savedR,now)
                    +L"|Case  "+boxLabel,rowId,podsCharging(p));
                if(noAggregate || recent(now,last,30000+slack()))continue;
                // Keep a separately supplied aggregate distinct from saved ears.
                displayName=d.name.substr(0,104)+L" (overall)";
                rowId+=L"o";
            } else if(savedBox>=0 || p.box.value>=0)
                add(1,L'A',d.name.substr(0,115)+L" case",boxLabel,rowId,podsCharging(p));
        }
        if(d.cells.size()>1){
            size_t index=0;
            for(auto const& cell:d.cells)
                add(1,kind,displayName.substr(0,98)+L" · Battery "+std::to_wstring(index+1),cell.text(now,45000),rowId+L"."+std::to_wstring(index+1)),++index;
            continue;
        }
        const Tick live=10000+slack();
        Reading os{d.level,d.levelTime};
        Reading choice=d.reported;
        Tick threshold=live;
        if(!d.cells.empty()&&d.cells.front().when>=choice.when){
            choice=d.cells.front();threshold=45000;
        }
        if(choice.value<0||(!recent(now,choice.when,threshold)&&os.value>=0&&os.when>choice.when)){
            choice=os;threshold=live;
        }
        if(!d.chargeBand.empty() && (choice.value<0 ||
           (!recent(now,choice.when,threshold) && d.bandTime>choice.when))) {
            add(1,kind,d.name,(recent(now,d.bandTime,live)?L""s:L"Last reported "s)+d.chargeBand,rowId);
            continue;
        }
        add(choice.value>=0?1:d.receiverOnly?3:2,kind,displayName,choice.text(now,threshold),rowId,power);
    }
    for(auto const& [pid,entry]:recentPairs) {
        if(!entry.lost||entry.name.empty()||connected.contains(entry.id))continue;
        auto hit=headsets.find(entry.id);
        if(hit==headsets.end()||hit->second.box.when<=entry.lost)continue;
        add(0,L'A',entry.name.substr(0,115)+L" case",hit->second.caseMissing?historicalText(hit->second.box.value):hit->second.box.text(now,10000),publicId(entry.id),podsCharging(hit->second));
    }
    // The Quick Settings panel accepts 48 complete rows in 8192 UTF-16 units.
    std::stable_sort(output.begin(),output.end(),[](auto const& a,auto const& b){return a.first<b.first;});
    wstring rows=std::to_wstring(now)+L"\n";
    size_t count=0;
    for(auto const& [priority,row]:output){
        if(count>=48)break;
        if(rows.size()+row.size()>=8192)continue;
        rows+=row;++count;
    }
    return rows;
}

#ifndef BATTERY_FIXTURES
static std::mutex publishLock;
static wstring published;

wstring latestSnapshot() {
    std::lock_guard lock(publishLock);
    return published;
}

// Sources sleep between passes, but look again at once when Windows reports a device coming or going.

void wakeReader() {
    wokenAt=GetTickCount64();
    { std::lock_guard lock(wakeLock); ++wakeCount; }
    wakeSignal.notify_all();
}
void setReaderPace(Pace wanted) {
    static std::atomic<int> current=-1;
    if(current.exchange(int(wanted))==int(wanted))return;
    paceBefore=pace.load();
    paceChanged=GetTickCount64();
    pace=wanted==Pace::Normal?normalPace:wanted==Pace::Saving?savingPace:120000;
    wakeReader();
}
void setMoreReceivers(bool on) {
    if(vendorReceivers.exchange(on)!=on)wakeReader();
}

static void waitForNextPass(Source source) {
    thread_local unsigned seen=0;
    // Devices that come or go wake this up, so passes only have to catch changed levels.
    DWORD wait=pace>=120000?60000:pace>=savingPace?60000:30000;
    if(source==Usb&&receiverNeedsPolling&&pace<120000)wait=2500;
    std::unique_lock lock(wakeLock);
    if(!wakeSignal.wait_for(lock,std::chrono::milliseconds(wait),[]{return seen!=wakeCount;}))return;
    // One device arrives as a burst of notifications. Let it settle.
    lock.unlock();
    Sleep(1200);
    lock.lock();
    seen=wakeCount;
}

static DWORD CALLBACK deviceChanged(HCMNOTIFICATION,PVOID,CM_NOTIFY_ACTION action,PCM_NOTIFY_EVENT_DATA,DWORD) {
    if(action==CM_NOTIFY_ACTION_DEVICEINTERFACEARRIVAL||action==CM_NOTIFY_ACTION_DEVICEINTERFACEREMOVAL)wakeReader();
    return ERROR_SUCCESS;
}

static BluetoothLEAdvertisementWatcher listen() {
    BluetoothLEAdvertisementWatcher watcher;
    // Only Apple's (76) frames that start with an AirPods status (7). The radio driver drops everything else.
    Windows::Storage::Streams::DataWriter start;
    start.WriteBytes(std::array<uint8_t,3>{0x4c,0,7});
    watcher.AdvertisementFilter().BytePatterns().Append(BluetoothLEAdvertisementBytePattern(0xff,0,start.DetachBuffer()));
    watcher.Received([](auto const&,auto const& event) noexcept {
        try { receive(event); } catch (...) {}
    });
    watcher.Start();
    return watcher;
}

static void startWorkers() {
    auto workers=sourceWorkers([](Source source){
        thread_local const bool ready=[](){init_apartment();return true;}();
        if(ready)scanSource(source);
    },[](Source source){waitForNextPass(source);return true;});
    for(auto& thread:workers)thread.detach();
    CM_NOTIFY_FILTER filter{};
    filter.cbSize=sizeof(filter);
    filter.Flags=CM_NOTIFY_FILTER_FLAG_ALL_INTERFACE_CLASSES;
    filter.FilterType=CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE;
    HCMNOTIFICATION notification{};
    if(CM_Register_Notification(&filter,nullptr,deviceChanged,&notification)!=CR_SUCCESS)logLine("reader: no device notifications");
}

void runReader() {
    HKEY state{};
    BluetoothLEAdvertisementWatcher watcher{nullptr};
    bool started=false;
    for (int failures=0;;) try {
        if(!started) {
            init_apartment();
            startWorkers();
            started=true;
        }
        // Volatile, so it disappears at sign-out. The Quick Settings panel reads the list from here.
        if(!state&&RegCreateKeyExW(HKEY_CURRENT_USER,stateKey,0,nullptr,REG_OPTION_VOLATILE,KEY_SET_VALUE,
                                   nullptr,&state,nullptr)!=ERROR_SUCCESS)state=nullptr;
        static Tick looked=0;
        if(pace<120000&&!recent(GetTickCount64(),looked,5000)) {
            looked=GetTickCount64();
            static uint64_t before=connectedDevices();
            if(const auto now=connectedDevices();now!=before)before=now,wakeReader();
        }
        auto data = snapshot();
        try {
            const Tick now=GetTickCount64();
            static Tick began=0,gaveUp=0;
            bool wanted;
            {
                std::lock_guard lock(stateLock);
                wanted=shouldListen(now);
            }
            // A pair that stays silent, or that can't be told from another one, isn't worth listening to all the time.
            if(!wanted)began=0;
            else if(recent(now,gaveUp,20000))wanted=false;
            else if(!began)began=now;
            else if(!recent(now,began,40000))gaveUp=now,began=0,wanted=false;
            if(watcher&&(!wanted||watcher.Status()==BluetoothLEAdvertisementWatcherStatus::Aborted||
                         watcher.Status()==BluetoothLEAdvertisementWatcherStatus::Stopped)) {
                if(!wanted)watcher.Stop();
                watcher=nullptr;
            }
            if(wanted&&!watcher)watcher=listen();
        } catch (...) { watcher = nullptr; }
        if(state&&RegSetValueExW(state,L"Readings",0,REG_SZ,reinterpret_cast<BYTE const*>(data.c_str()),
                                 DWORD((data.size()+1)*sizeof(wchar_t)))!=ERROR_SUCCESS) {
            RegCloseKey(state);
            state=nullptr;
        }
        {
            std::lock_guard lock(publishLock);
            published=std::move(data);
        }
        failures=0;
        static unsigned seen=0;
        std::unique_lock lock(newsLock);
        newsSignal.wait_for(lock,std::chrono::milliseconds(pace>=120000?4000:3000),[]{return seen!=newsCount;});
        seen=newsCount;
    } catch (...) {
        if(++failures<=3)logLine("reader: stopped by an error, starting again");
        Sleep(failures<10?2000:30000);
    }
}
#endif