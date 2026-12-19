#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivsthostapplication.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/ivstpluginterfacesupport.h"

namespace mini {
using namespace Steinberg;
using namespace Steinberg::Vst;
using Bytes = std::vector<unsigned char>;
inline bool same(const TUID a, const TUID b) { return !memcmp(a, b, 16); }
template <class T> void drop(T *&p) {
    if (p) {
        p->release();
        p = nullptr;
    }
}
template <class T> void query(FUnknown *p, const TUID iid, T *&out) {
    void *v = nullptr;
    if (p && p->queryInterface(iid, &v) == kResultOk)
        out = static_cast<T *>(v);
}

// Each borrowed interface lives for the full duration of the relevant call or session.
#define QUERY(I)                                                                                             \
    tresult PLUGIN_API queryInterface(const TUID id, void **out) override {                                  \
        *out = nullptr;                                                                                      \
        if (!same(id, I##_iid) && !same(id, FUnknown_iid))                                                   \
            return kNoInterface;                                                                             \
        *out = static_cast<I *>(this);                                                                       \
        addRef();                                                                                            \
        return kResultOk;                                                                                    \
    }
#define BORROWED(I)                                                                                          \
    QUERY(I) uint32 PLUGIN_API addRef() override { return 2; }                                               \
    uint32 PLUGIN_API release() override { return 1; }
#define OWNED(I)                                                                                             \
    QUERY(I) std::atomic<uint32> refs{1};                                                                    \
    uint32 PLUGIN_API addRef() override { return ++refs; }                                                   \
    uint32 PLUGIN_API release() override {                                                                   \
        auto n = --refs;                                                                                     \
        if (!n)                                                                                              \
            delete this;                                                                                     \
        return n;                                                                                            \
    }

struct Attributes final : IAttributeList {
    OWNED(IAttributeList)
    struct Value {
        int64 i = 0;
        double d = 0;
        std::basic_string<TChar> s;
        Bytes bytes;
    };
    std::map<std::string, Value> values;
    tresult PLUGIN_API setInt(AttrID k, int64 v) override {
        values[k].i = v;
        return kResultOk;
    }
    tresult PLUGIN_API getInt(AttrID k, int64 &v) override {
        if (!values.count(k))
            return kResultFalse;
        v = values[k].i;
        return kResultOk;
    }
    tresult PLUGIN_API setFloat(AttrID k, double v) override {
        values[k].d = v;
        return kResultOk;
    }
    tresult PLUGIN_API getFloat(AttrID k, double &v) override {
        if (!values.count(k))
            return kResultFalse;
        v = values[k].d;
        return kResultOk;
    }
    tresult PLUGIN_API setString(AttrID k, const TChar *v) override {
        values[k].s = v;
        return kResultOk;
    }
    tresult PLUGIN_API getString(AttrID k, TChar *v, uint32 n) override {
        if (!values.count(k) || n < 2)
            return kResultFalse;
        auto &s = values[k].s;
        auto count = std::min<size_t>(s.size(), n / 2 - 1);
        memcpy(v, s.data(), count * 2);
        v[count] = 0;
        return kResultOk;
    }
    tresult PLUGIN_API setBinary(AttrID k, const void *data, uint32 n) override {
        auto &b = values[k].bytes;
        b.resize(n);
        if (n)
            memcpy(b.data(), data, n);
        return kResultOk;
    }
    tresult PLUGIN_API getBinary(AttrID k, const void *&data, uint32 &n) override {
        if (!values.count(k))
            return kResultFalse;
        auto &b = values[k].bytes;
        data = b.data();
        n = (uint32)b.size();
        return kResultOk;
    }
};
struct Message final : IMessage {
    OWNED(IMessage)
    Attributes *attrs = new Attributes;
    std::string id;
    ~Message() { drop(attrs); }
    FIDString PLUGIN_API getMessageID() override { return id.c_str(); }
    void PLUGIN_API setMessageID(FIDString s) override { id = s ? s : ""; }
    IAttributeList *PLUGIN_API getAttributes() override { return attrs; }
};
struct Stream final : IBStream {
    BORROWED(IBStream)
    static constexpr int limit = 128 * 1024 * 1024;
    Bytes b;
    int64 pos = 0;
    bool failed = false;
    tresult PLUGIN_API read(void *v, int32 n, int32 *done) override {
        if (done)
            *done = 0;
        if (n < 0 || (!v && n))
            return kInvalidArgument;
        int got = (int)std::clamp<int64>((int64)b.size() - pos, 0, n);
        if (got)
            memcpy(v, b.data() + pos, got);
        pos += got;
        if (done)
            *done = got;
        return got || !n ? kResultOk : kResultFalse;
    }
    tresult PLUGIN_API write(void *v, int32 n, int32 *done) override {
        if (done)
            *done = 0;
        if (n < 0 || (!v && n) || pos + n > limit) {
            failed = true;
            return kInvalidArgument;
        }
        if (pos + n > (int64)b.size())
            b.resize(pos + n);
        if (n)
            memcpy(b.data() + pos, v, n);
        pos += n;
        if (done)
            *done = n;
        return kResultOk;
    }
    tresult PLUGIN_API seek(int64 n, int32 mode, int64 *result) override {
        int64 start = mode == 0 ? 0 : mode == 1 ? pos : (int64)b.size();
        if (mode < 0 || mode > 2 || n < -start || n > limit - start)
            return kInvalidArgument;
        pos = start + n;
        if (result)
            *result = pos;
        return kResultOk;
    }
    tresult PLUGIN_API tell(int64 *v) override {
        if (!v)
            return kInvalidArgument;
        *v = pos;
        return kResultOk;
    }
};
struct Events final : IEventList {
    BORROWED(IEventList)
    Event list[3072];
    int32 count = 0;
    int32 PLUGIN_API getEventCount() override { return count; }
    tresult PLUGIN_API getEvent(int32 i, Event &e) override {
        if (i < 0 || i >= count)
            return kInvalidArgument;
        e = list[i];
        return kResultOk;
    }
    tresult PLUGIN_API addEvent(Event &e) override {
        if (count >= 3072)
            return kResultFalse;
        list[count++] = e;
        return kResultOk;
    }
};
struct Queue final : IParamValueQueue {
    BORROWED(IParamValueQueue)
    ParamID id = 0;
    double val = 0;
    int32 offset = 0, n = 0;
    ParamID PLUGIN_API getParameterId() override { return id; }
    int32 PLUGIN_API getPointCount() override { return n; }
    tresult PLUGIN_API getPoint(int32 i, int32 &at, double &v) override {
        if (i || !n)
            return kInvalidArgument;
        at = offset;
        v = val;
        return kResultOk;
    }
    tresult PLUGIN_API addPoint(int32 at, double v, int32 &i) override {
        offset = at;
        val = v;
        n = 1;
        i = 0;
        return kResultOk;
    }
};
struct Params final : IParameterChanges {
    BORROWED(IParameterChanges)
    Queue q[1024];
    int32 count = 0;
    int32 PLUGIN_API getParameterCount() override { return count; }
    IParamValueQueue *PLUGIN_API getParameterData(int32 i) override {
        return i >= 0 && i < count ? &q[i] : nullptr;
    }
    IParamValueQueue *PLUGIN_API addParameterData(const ParamID &id, int32 &i) override {
        for (i = 0; i < count; ++i)
            if (q[i].id == id)
                return &q[i];
        if (count == 1024)
            return nullptr;
        q[i].id = id;
        q[i].n = 0;
        return &q[count++];
    }
    void set(ParamID id, double value) {
        int32 i = 0;
        auto p = addParameterData(id, i);
        if (p)
            p->addPoint(0, value, i);
    }
};

// Single producer and single consumer. Each source uses its own queue.
template <class T, unsigned N = 1024> struct Ring {
    T data[N];
    std::atomic<unsigned> head{0}, tail{0};
    bool push(T t) {
        unsigned i = head.load(std::memory_order_relaxed), next = (i + 1) % N;
        if (next == tail.load(std::memory_order_acquire))
            return false;
        data[i] = t;
        head.store(next, std::memory_order_release);
        return true;
    }
    bool pop(T &t) {
        unsigned i = tail.load(std::memory_order_relaxed);
        if (i == head.load(std::memory_order_acquire))
            return false;
        t = data[i];
        tail.store((i + 1) % N, std::memory_order_release);
        return true;
    }
    void clear() { tail.store(head.load()); }
};
struct Edit {
    ParamID id;
    double val;
};
struct Host final : IHostApplication, IComponentHandler, IPlugFrame, IPlugInterfaceSupport {
    Ring<Edit, 4096> edits, feedback;
    std::atomic<int> restart{0};
    std::atomic<bool> panic{false};
    Ring<unsigned> midi, keys;
    tresult (*resize)(IPlugView *, ViewRect *) = nullptr;
    uint32 PLUGIN_API addRef() override { return 2; }
    uint32 PLUGIN_API release() override { return 1; }
    tresult PLUGIN_API queryInterface(const TUID id, void **out) override {
        *out = nullptr;
        if (same(id, IHostApplication_iid) || same(id, FUnknown_iid))
            *out = static_cast<IHostApplication *>(this);
        if (same(id, IComponentHandler_iid))
            *out = static_cast<IComponentHandler *>(this);
        if (same(id, IPlugFrame_iid))
            *out = static_cast<IPlugFrame *>(this);
        if (same(id, IPlugInterfaceSupport_iid))
            *out = static_cast<IPlugInterfaceSupport *>(this);
        if (!*out)
            return kNoInterface;
        addRef();
        return kResultOk;
    }
    tresult PLUGIN_API isPlugInterfaceSupported(const TUID id) override {
        return same(id, IMidiMapping_iid) || same(id, IComponent_iid) || same(id, IEditController_iid) ||
                       same(id, IAudioProcessor_iid) || same(id, IConnectionPoint_iid)
                   ? kResultTrue
                   : kResultFalse;
    }
    tresult PLUGIN_API getName(String128 dst) override {
        const char16_t s[] = u"MiniHost";
        memcpy(dst, s, sizeof s);
        return kResultOk;
    }
    tresult PLUGIN_API createInstance(TUID cid, TUID iid, void **out) override {
        *out = nullptr;
        if (same(cid, IMessage_iid) && same(iid, cid))
            *out = static_cast<IMessage *>(new Message);
        if (same(cid, IAttributeList_iid) && same(iid, cid))
            *out = static_cast<IAttributeList *>(new Attributes);
        return *out ? kResultOk : kNoInterface;
    }
    tresult PLUGIN_API beginEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API endEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API performEdit(ParamID id, double v) override {
        return edits.push({id, v}) ? kResultOk : kResultFalse;
    }
    tresult PLUGIN_API restartComponent(int32 f) override {
        restart.fetch_or(f);
        return kResultOk;
    }
    tresult PLUGIN_API resizeView(IPlugView *v, ViewRect *r) override {
        return resize ? resize(v, r) : kResultFalse;
    }
};
} // namespace mini
