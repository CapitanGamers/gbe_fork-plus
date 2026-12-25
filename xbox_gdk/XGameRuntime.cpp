#include <windows.h>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>

struct XUser { uint64_t xuid; std::string gamertag; };
struct XTaskQueueObject { uint32_t dummy; };
struct XStoreContext { uint32_t dummy; };
struct XGameSaveProvider { std::string config_id; };

struct XAsyncBlock {
    XTaskQueueObject* queue;
    void* context;
    void (CALLBACK* callback)(XAsyncBlock* block);
    uintptr_t internal[4];
};

struct XStoreGameLicense {
    char skuStoreId[18];
    bool isActive;
    bool isTrialOwnedByThisUser;
    bool isDiscLicense;
    bool isTrial;
    uint32_t trialTimeRemainingInSeconds;
    char trialUniqueId[64];
    int64_t expirationDate;
};

static bool g_initialized = false;
static XUser g_user = { 0x01100001DEADBEEFULL, "SteamEMPlayer" };

static void complete_async_block(XAsyncBlock* async, HRESULT hr, size_t result_size = 0)
{
    if (!async) return;
    async->internal[0] = static_cast<uintptr_t>(static_cast<uint32_t>(hr));
    async->internal[1] = static_cast<uintptr_t>(result_size);
    async->internal[2] = 1; // completed flag
    if (async->callback) async->callback(async);
}

extern "C" {

HRESULT WINAPI XGameRuntimeInitialize() {
    g_initialized = true;
    return S_OK;
}

void WINAPI XGameRuntimeUninitialize() {
    g_initialized = false;
}

HRESULT WINAPI XTaskQueueCreate(uint32_t, uint32_t, XTaskQueueObject** q) {
    if (!q) return E_INVALIDARG;
    *q = new (std::nothrow) XTaskQueueObject{1};
    return *q ? S_OK : E_OUTOFMEMORY;
}

void WINAPI XTaskQueueCloseHandle(XTaskQueueObject* q) {
    delete q;
}

bool WINAPI XTaskQueueDispatch(XTaskQueueObject*, uint32_t, uint32_t) {
    return false;
}

HRESULT WINAPI XTaskQueueSubmitCallback(XTaskQueueObject*, uint32_t, void* ctx, void (CALLBACK* cb)(void*, bool)) {
    if (cb) cb(ctx, false);
    return S_OK;
}

HRESULT WINAPI XAsyncGetStatus(XAsyncBlock* async, bool) {
    if (!async) return E_INVALIDARG;
    if (async->internal[2] == 0) return S_OK;
    return static_cast<HRESULT>(static_cast<uint32_t>(async->internal[0]));
}

HRESULT WINAPI XAsyncGetResultSize(XAsyncBlock* async, size_t* bufferSize) {
    if (!async || !bufferSize) return E_INVALIDARG;
    *bufferSize = static_cast<size_t>(async->internal[1]);
    return XAsyncGetStatus(async, false);
}

void WINAPI XAsyncComplete(XAsyncBlock* async, HRESULT result, size_t requiredBufferSize) {
    complete_async_block(async, result, requiredBufferSize);
}

HRESULT WINAPI XAsyncRun(XAsyncBlock* async, HRESULT (CALLBACK* work)(XAsyncBlock*)) {
    if (!async) return E_INVALIDARG;
    const HRESULT hr = work ? work(async) : S_OK;
    complete_async_block(async, hr, 0);
    return S_OK;
}

HRESULT WINAPI XUserAddAsync(uint32_t, XAsyncBlock* async) {
    if (!async) return E_INVALIDARG;
    complete_async_block(async, S_OK, sizeof(XUser*));
    return S_OK;
}

HRESULT WINAPI XUserAddResult(XAsyncBlock*, XUser** u) {
    if (!u) return E_INVALIDARG;
    *u = &g_user;
    return S_OK;
}

void WINAPI XUserCloseHandle(XUser*) {}

HRESULT WINAPI XUserGetId(XUser* u, uint64_t* id) {
    if (!id) return E_INVALIDARG;
    *id = u ? u->xuid : g_user.xuid;
    return S_OK;
}

HRESULT WINAPI XUserGetGamertag(XUser* u, int, size_t sz, char* buf, size_t* used) {
    if (!buf || sz == 0) return E_INVALIDARG;
    const std::string& t = u ? u->gamertag : g_user.gamertag;
    strncpy_s(buf, sz, t.c_str(), _TRUNCATE);
    if (used) *used = strlen(buf) + 1;
    return S_OK;
}

HRESULT WINAPI XUserGetState(XUser*, uint32_t* st) {
    if (!st) return E_INVALIDARG;
    *st = 0; // XUserState::SignedIn
    return S_OK;
}

HRESULT WINAPI XGameSaveInitializeProvider(XUser*, const char* configId, bool, XGameSaveProvider** provider) {
    if (!provider) return E_INVALIDARG;
    *provider = new (std::nothrow) XGameSaveProvider{configId ? configId : ""};
    return *provider ? S_OK : E_OUTOFMEMORY;
}

HRESULT WINAPI XGameSaveInitializeProviderAsync(XUser*, const char*, bool, XAsyncBlock* async) {
    if (!async) return E_INVALIDARG;
    complete_async_block(async, S_OK, sizeof(XGameSaveProvider*));
    return S_OK;
}

HRESULT WINAPI XGameSaveInitializeProviderResult(XAsyncBlock*, XGameSaveProvider** provider) {
    if (!provider) return E_INVALIDARG;
    *provider = new (std::nothrow) XGameSaveProvider{};
    return *provider ? S_OK : E_OUTOFMEMORY;
}

void WINAPI XGameSaveCloseProvider(XGameSaveProvider* provider) {
    delete provider;
}

HRESULT WINAPI XStoreCreateContext(const XUser*, XStoreContext** ctx) {
    if (!ctx) return E_INVALIDARG;
    *ctx = new (std::nothrow) XStoreContext{1};
    return *ctx ? S_OK : E_OUTOFMEMORY;
}

void WINAPI XStoreCloseContextHandle(XStoreContext* ctx) {
    delete ctx;
}

HRESULT WINAPI XStoreQueryGameLicenseAsync(XStoreContext*, XAsyncBlock* async) {
    if (!async) return E_INVALIDARG;
    complete_async_block(async, S_OK, sizeof(XStoreGameLicense));
    return S_OK;
}

HRESULT WINAPI XStoreQueryGameLicenseResult(XAsyncBlock*, XStoreGameLicense* lic) {
    if (!lic) return E_INVALIDARG;
    memset(lic, 0, sizeof(*lic));
    lic->isActive = true;
    lic->isTrial = false;
    return S_OK;
}

}
