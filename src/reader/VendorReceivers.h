// Battery requests for Logitech (HID++ 2.0), Razer and SteelSeries receivers. Off unless the user turns them on, because
// nobody has tried them on real hardware yet. Every request only reads, and only goes to an interface that matches a known
// vendor, product, usage and report size. The protocols are described by the Solaar, OpenRazer, rivalcfg and HeadsetControl
// projects.
#include <atomic>

static std::atomic<bool> vendorReceivers=false;

enum class Vendor {None,Logitech,Razer,NovaHeadset,ArctisHeadset,AeroxMouse,Kysona};
struct VendorInterface { Vendor vendor=Vendor::None; unsigned product=0; wstring path; };
struct VendorReading { int index=0; wstring name; int level=-1; bool charging=false; };

static bool oneOf(unsigned value,std::initializer_list<unsigned> list) {
    return std::find(list.begin(),list.end(),value)!=list.end();
}
static Vendor vendorFor(unsigned vendor,unsigned product,HIDP_CAPS const& caps) {
    if(vendor==0x046d && caps.UsagePage==0xff00 && caps.Usage==2 && caps.InputReportByteLength==20 && caps.OutputReportByteLength==20)
        return Vendor::Logitech;
    if(vendor==0x1532 && caps.UsagePage==1 && caps.Usage==2 && caps.FeatureReportByteLength==91 &&
       oneOf(product,{0x7b,0x7d,0x83,0x88,0x90,0x94,0x9c,0xa6,0xab,0xb7,0xb8,0xc1,0xc3,0xc5,0xcd}))return Vendor::Razer;
    if(vendor==0x1038) {
        if(caps.UsagePage==0xffc0 && caps.Usage==1 && caps.OutputReportByteLength>=3 && oneOf(product,
           {0x2202,0x2206,0x223a,0x227a,0x22a4,0x22a1,0x227e,0x2258,0x229e,0x22ad,0x22a9,0x22a5}))return Vendor::NovaHeadset;
        if(caps.UsagePage==0xff43 && caps.Usage==0x202 && caps.OutputReportByteLength>=3 && oneOf(product,{0x1260,0x12ad}))
            return Vendor::ArctisHeadset;
        if(caps.UsagePage>=0xff00 && caps.OutputReportByteLength>=3 && oneOf(product,{0x1838,0x1878}))return Vendor::AeroxMouse;
    }
    if(vendor==0x3554 && product==0xf5d5 && caps.UsagePage==0xff02 && caps.Usage==2 &&
       caps.InputReportByteLength==17 && caps.OutputReportByteLength==17)return Vendor::Kysona;
    return Vendor::None;
}

// ---------------------------------------------------------------- reading the answers

// Unified battery (0x1004) and the older battery status (0x1000).
static VendorReading logitechBattery(bool unified,BYTE const* p) {
    VendorReading r;
    if(p[0]>100)return r;
    const int coarse=unified ? (p[1]&8?90:p[1]&4?50:p[1]&2?20:p[1]&1?5:-1) : -1;
    r.level=p[0]?p[0]:coarse;            // zero means that the device only knows a rough level
    r.charging=p[2]>=1&&p[2]<=(unified?3:4)&&!(unified&&p[2]==3);
    return r;
}
static BYTE razerChecksum(BYTE const* report) { // without the report ID
    BYTE sum=0;
    for(int i=2;i<88;++i)sum^=report[i];
    return sum;
}
static int razerLevel(BYTE const* report) {
    if(report[0]!=2 || report[6]!=7 || report[7]!=0x80 || razerChecksum(report)!=report[88])return -1;
    return (report[9]*100+127)/255;
}
static VendorReading novaBattery(unsigned product,BYTE const* reply) { // starts at the request byte's position
    VendorReading r;
    if(reply[0]!=0xb0 || !reply[2])return r;     // switched off
    const bool steps=oneOf(product,{0x2202,0x2206,0x223a,0x227a,0x22a4});
    r.level=steps ? (reply[1]<=4?reply[1]*25:-1) : (reply[1]<=100?reply[1]:-1);
    r.charging=reply[2]==1||reply[2]==2;
    return r;
}
static VendorReading aeroxBattery(BYTE value) {
    VendorReading r;
    const int level=((value&0x7f)-1)*5;
    if(level>=0&&level<=100)r.level=level;
    r.charging=(value&0x80)!=0;
    return r;
}
static BYTE kysonaChecksum(BYTE const* report) {
    BYTE sum=0;
    for(int i=0;i<16;++i)sum+=report[i];
    return BYTE(0x55-sum);
}
static VendorReading kysonaBattery(BYTE const* reply) {
    VendorReading r;
    if(reply[0]!=8 || reply[1]!=4 || reply[16]!=kysonaChecksum(reply) || reply[5]!=2 || reply[6]>100 || reply[7]>1)return r;
    r.name=L"Kysona M600";
    r.level=reply[6];
    r.charging=reply[7]==1;
    return r;
}

// ---------------------------------------------------------------- asking

// Sends one report and returns the first answer that the caller accepts.
template<class Accept>
static std::vector<BYTE> ask(HANDLE file,std::vector<BYTE> request,size_t inputLength,DWORD timeout,Accept accept) {
    Handle done(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    if(!done.value)return {};
    OVERLAPPED op{};op.hEvent=done;
    if(!finishIO(file,op,WriteFile(file,request.data(),DWORD(request.size()),nullptr,&op),400))return {};
    const Tick until=sampleTime()+timeout;
    for(int i=0;i<16;++i) {
        const Tick now=sampleTime();
        if(now>=until)break;
        std::vector<BYTE> reply(inputLength);
        op={};op.hEvent=done;
        const DWORD count=finishIO(file,op,ReadFile(file,reply.data(),DWORD(reply.size()),nullptr,&op),DWORD(until-now));
        if(!count)break;
        if(count==reply.size()&&accept(reply))return reply;
    }
    return {};
}

static std::vector<VendorReading> askLogitech(HANDLE file) {
    constexpr BYTE self=0x0b; // marks our own requests, so answers for other programs are ignored
    std::vector<VendorReading> found;
    for(BYTE device=1;device<=6;++device) {
        const auto call=[&](BYTE feature,BYTE function,std::initializer_list<BYTE> values={}) {
            std::vector<BYTE> request(20);
            request[0]=0x11;request[1]=device;request[2]=feature;request[3]=BYTE(function<<4|self);
            std::copy(values.begin(),values.end(),request.begin()+4);
            return ask(file,request,20,250,[&](auto const& r){return r[0]==0x11&&r[1]==device&&r[2]==feature&&r[3]==request[3];});
        };
        const auto featureIndex=[&](USHORT id)->BYTE {
            auto r=call(0,0,{BYTE(id>>8),BYTE(id)});
            return r.empty()?0:r[4];
        };
        BYTE index=featureIndex(0x1004);
        const bool unified=index!=0;
        if(!unified&&!(index=featureIndex(0x1000)))continue;
        auto reply=call(index,unified?1:0);
        if(reply.empty())continue;
        auto r=logitechBattery(unified,reply.data()+4);
        r.index=device;
        if(const BYTE names=featureIndex(5))if(auto count=call(names,0);!count.empty())
            for(BYTE at=0;at<count[4]&&at<64;) {
                auto text=call(names,1,{at});
                if(text.empty())break;
                for(int i=4;i<20&&at<count[4];++i,++at)r.name+=wchar_t(text[i]>=32&&text[i]<127?text[i]:L' ');
            }
        found.push_back(r);
    }
    return found;
}
static std::vector<VendorReading> askRazer(HANDLE file,unsigned product) {
    BYTE report[91]{};
    report[2]=product==0x7d?0x3f:0x1f;  // transaction
    if(product==0x7b)report[2]=0xff;
    report[6]=2;report[7]=7;report[8]=0x80;
    report[89]=razerChecksum(report+1);
    if(!HidD_SetFeature(file,report,sizeof report))return {};
    Sleep(60);
    BYTE reply[91]{};
    if(!HidD_GetFeature(file,reply,sizeof reply))return {};
    VendorReading r;r.level=razerLevel(reply+1);
    // A sleeping mouse answers with zero.
    return r.level>0?std::vector{r}:std::vector<VendorReading>{};
}
static std::vector<VendorReading> askSteelSeries(HANDLE file,VendorInterface const& i,HIDP_CAPS const& caps) {
    std::vector<BYTE> request(caps.OutputReportByteLength);
    VendorReading r;
    if(i.vendor==Vendor::NovaHeadset) {
        request[1]=0xb0;
        auto reply=ask(file,request,caps.InputReportByteLength,500,[](auto const& b){return b.size()>=4&&b[1]==0xb0;});
        if(!reply.empty())r=novaBattery(i.product,reply.data()+1);
    } else if(i.vendor==Vendor::ArctisHeadset) {
        request[0]=6;request[1]=0x18;
        auto reply=ask(file,request,caps.InputReportByteLength,500,[](auto const& b){return b.size()>=3&&b[0]==6&&b[1]==0x18;});
        if(!reply.empty()&&reply[2]<=100)r.level=reply[2];
    } else {
        request[1]=0xd2;
        auto reply=ask(file,request,caps.InputReportByteLength,500,[](auto const& b){return b.size()>=3&&b[1]==0xd2;});
        if(!reply.empty())r=aeroxBattery(reply[2]);
    }
    return r.level>=0?std::vector{r}:std::vector<VendorReading>{};
}

static std::vector<VendorReading> askKysona(HANDLE file) {
    auto call=[&](BYTE command,DWORD timeout) {
        std::vector<BYTE> request(17);
        request[0]=8;request[1]=command;
        request[16]=kysonaChecksum(request.data());
        return ask(file,request,17,timeout,[&](auto const& r){
            return r.size()==17&&r[0]==8&&r[1]==command&&r[16]==kysonaChecksum(r.data());
        });
    };
    auto online=call(3,300);
    if(online.empty()||online[6]!=1)return {};
    Sleep(20);
    auto power=call(4,600);
    if(power.empty())return {};
    auto r=kysonaBattery(power.data());
    return r.level>=0?std::vector{r}:std::vector<VendorReading>{};
}

// Asks at most once a minute, so a sleeping mouse isn't kept awake. An answer counts as live until the next one is due.
static std::vector<VendorReading> vendorBatteries(VendorInterface const& i) {
    struct Memory { Tick asked=0,answered=0; std::vector<VendorReading> readings; };
    static std::map<wstring,Memory> memory;
    auto& m=memory[i.path];
    Tick now=sampleTime();
    const Tick interval=i.vendor==Vendor::Kysona&&m.readings.empty()?5000:60000;
    if(!recent(now,m.asked,interval)) {
        m.asked=now;
        const DWORD access=i.vendor==Vendor::Razer?0:GENERIC_READ|GENERIC_WRITE;
        Handle file(CreateFileW(i.path.c_str(),access,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
                                i.vendor==Vendor::Razer?0:FILE_FLAG_OVERLAPPED,nullptr));
        std::vector<VendorReading> fresh;
        if(file.value!=INVALID_HANDLE_VALUE) {
            PHIDP_PREPARSED_DATA data=nullptr;
            HIDP_CAPS caps{};
            if(HidD_GetPreparsedData(file,&data)){HidP_GetCaps(data,&caps);HidD_FreePreparsedData(data);}
            if(i.vendor==Vendor::Logitech)fresh=askLogitech(file);
            else if(i.vendor==Vendor::Razer)fresh=askRazer(file,i.product);
            else if(i.vendor==Vendor::Kysona)fresh=askKysona(file);
            else if(caps.OutputReportByteLength>=3&&caps.InputReportByteLength>=3)fresh=askSteelSeries(file,i,caps);
        }
        now=sampleTime();
        if(!fresh.empty()){m.readings=std::move(fresh);m.answered=now;}
    }
    if(!recent(now,m.answered,150000))m.readings.clear();
    return m.readings;
}
