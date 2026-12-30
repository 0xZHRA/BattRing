// Use the Windows container and Apple product ID together. Randomized BLE
// addresses, model alone and user-visible names are unsuitable as cache keys.
// All calls run under stateLock. Disk values never carry a live timestamp.
static constexpr wchar_t caseKey[]=L"Software\\BattRing\\History";
static std::map<wstring,int> partMemory;
static std::map<wstring,Tick> failedPartWrites;
#ifdef BATTERY_FIXTURES
static std::map<wstring,DWORD> testHistory;
static bool failPartWrite=false;
#endif
static wstring historyIdentity(wstring const& id,unsigned model) {
    if((model>>8)!=0x20)return {};
    auto container=parseContainer(id);
    return container.empty()?L"":container+L"."+std::to_wstring(model);
}
static bool validPartLevel(DWORD value){return value<=100 && value%10==0;}
static int previousLevel(wstring const& key) {
    if(key.empty())return -1;
    auto [it,added]=partMemory.try_emplace(key,-1);
    if(added) {
        [[maybe_unused]] DWORD n=0;
#ifdef BATTERY_FIXTURES
        if(auto row=testHistory.find(key);row!=testHistory.end() && validPartLevel(row->second))
            it->second=int(row->second);
#else
        DWORD bytes=sizeof(n);
        if(RegGetValueW(HKEY_CURRENT_USER,caseKey,key.c_str(),RRF_RT_REG_DWORD,nullptr,&n,&bytes)
           ==ERROR_SUCCESS && bytes==sizeof(n) && validPartLevel(n))it->second=int(n);
#endif
    }
    return it->second;
}
// Keep the original case key for upgrades. Each side has a separate value.
// Never append a suffix to an empty identity, even for an in-memory fallback.
static wstring sideKey(wstring const& base,bool left) {
    return base.empty()?wstring{}:base+(left?L".L":L".R");
}
static void saveHistory(wstring const& key,int value) {
    if(key.empty() || !validPartLevel(DWORD(value)))return;
    auto failure=failedPartWrites.find(key);
    if(previousLevel(key)==value && (failure==failedPartWrites.end() ||
       recent(sampleTime(),failure->second,10000)))return;
    partMemory[key]=value;
#ifdef BATTERY_FIXTURES
    bool ok=!failPartWrite;
    if(ok)testHistory[key]=DWORD(value);
#else
    DWORD n=DWORD(value);
    bool ok=RegSetKeyValueW(HKEY_CURRENT_USER,caseKey,key.c_str(),REG_DWORD,&n,sizeof(n))==ERROR_SUCCESS;
#endif
    if(ok)failedPartWrites.erase(key);
    else failedPartWrites[key]=sampleTime();
}
static void reportCase(Pods& pair,wstring const& id,unsigned model,int value) {
    pair.caseMissing=!validPartLevel(DWORD(value));
    if(pair.caseMissing)return;
    pair.box.report(value);
    saveHistory(historyIdentity(id,model),value);
}
static void reportEar(Reading& ear,wstring const& key,int value) {
    // An absent side is no longer live. Keep the last measurement in memory
    // even for an endpoint without a persistent container ID.
    if(!validPartLevel(DWORD(value))){ear.when=0;return;}
    ear.report(value);
    saveHistory(key,value);
}
static wstring historicalText(int n) {
    return n<0 ? L"Battery unavailable"s : L"Last reported "+std::to_wstring(n)+L"%";
}
static wstring caseText(Pods const& pair,int saved,Tick now) {
    if(pair.box.value<0)return historicalText(saved);
    if(pair.caseMissing)return historicalText(pair.box.value);
    return pair.box.text(now,30000+slack());
}
static wstring earText(Reading const& ear,int saved,Tick now) {
    if(ear.value<0)return historicalText(saved);
    if(!ear.when)return historicalText(ear.value);
    return ear.text(now,30000+slack());
}
