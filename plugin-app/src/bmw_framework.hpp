// Minimal EntryNav2 RHMI PluginApp framework declarations (C++98).
// Verified against EntryNav2 firmware 202005181837 libAppFramework.A.so & libCoreFramework.A.so.
#ifndef CARPLAY_HUD_BMW_FRAMEWORK_HPP
#define CARPLAY_HUD_BMW_FRAMEWORK_HPP

#include <stddef.h>

namespace bmw {
class IDispatcher;
class Bundle;
class Runnable;

class Parcel {
public:
    bool readBool(bool& out) const;          // _ZNK3bmw6Parcel8readBoolERb
};

enum RHMIInterfaceVersion { RHMI_INTERFACE_VERSION_1 = 1 };

template <typename T> class BasicString {
public:
    BasicString(const T* s);                 // _ZN3bmw11BasicStringIcEC1EPKc
    BasicString(const BasicString& other);
    ~BasicString();
    const T* raw() const { return m_data; }
private:
    T* m_data;
};

class TextID {
public:
    explicit TextID(unsigned id);            // _ZN3bmw6TextIDC1Ej
private:
    unsigned m_id, m_type;
};

template <typename R, typename A1, typename A2, typename A3, typename A4> struct Delegate {
    void* object;
    R (*stub)(void* object, A1 a1);
};
typedef Delegate<bool, const Parcel&, void, void, void> ActionDelegate;

const size_t kPluginAppStorage = 0x200;

class PluginApp {
public:
    PluginApp(IDispatcher& dispatcher, BasicString<char> name, unsigned major, unsigned minor,
              RHMIInterfaceVersion rhmi, const Bundle& params, const Bundle& config);
    void post(Runnable* runnable, unsigned delayMs);                   // _ZN3bmw9PluginApp4postEPNS_8RunnableEj
    void updateModel(unsigned modelId, bool value);                    // _ZN3bmw9PluginApp11updateModelEjb
    void updateModel(unsigned modelId, const TextID& text);            // _ZN3bmw9PluginApp11updateModelEjRKNS_6TextIDE
    void updateModel(unsigned modelId, const char* text);              // _ZN3bmw9PluginApp11updateModelEjPKc
    void updateModel(unsigned modelId, const BasicString<unsigned short>& text); // _ZN3bmw9PluginApp11updateModelEjRKNS_11BasicStringItEE
    void addHandler(unsigned actionId, const ActionDelegate& handler);                   // _ZN3bmw9PluginApp10addHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE
    void addHandler(unsigned stateId, unsigned eventId, const ActionDelegate& handler);  // _ZN3bmw9PluginApp10addHandlerEjjRKNS_8DelegateIbRKNS_6ParcelEvvvEE
    void triggerEvent(unsigned eventId);                               // _ZN3bmw9PluginApp12triggerEventEj
    bool onInit();
    void onFinalize();
private:
    unsigned char m_storage[kPluginAppStorage];
};
} // namespace bmw

namespace chud {
enum { kSlotOnError = 21, kSlotOnInit = 22, kSlotOnFinalize = 23, kVtblSlots = 34 };
} // namespace chud

#endif // CARPLAY_HUD_BMW_FRAMEWORK_HPP
