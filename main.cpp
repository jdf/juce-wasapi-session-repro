// Demonstrates what happens to a JUCE application's Windows audio
// sessions — the rows in the Windows Volume Mixer — as it opens,
// reopens, and switches WASAPI output devices.
//
// Two findings, both visible in this program's output:
//
// 1. juce_WASAPI_windows.cpp, WASAPIDeviceBase::initialiseStandardClient
//    passes an UNINITIALIZED stack GUID as the AudioSessionGuid to
//    IAudioClient::Initialize (an input-only parameter), so the session
//    a JUCE stream joins is named by stack garbage rather than the
//    process-default session (GUID_NULL). The garbage is a stale
//    fragment of the WAVEFORMATEXTENSIBLE staged earlier in the open —
//    the printed session identifiers embed it: cbSize 22, 32 valid
//    bits, the channel mask, the first bytes of
//    KSDATAFORMAT_SUBTYPE_IEEE_FLOAT — not GUID_NULL and not any GUID
//    chosen on purpose.
//
// 2. Streams that reach Initialize with different stack leftovers land
//    in different sessions, so the application accumulates rows. The
//    low-latency path (initialiseLowLatencyClient) passes nullptr and
//    joins the default session, so switching the device type and back
//    leaves this process with two sessions on one endpoint — and both
//    rows outlive their streams.
//
// The program opens the default output, reopens it, alternates between
// the first two output devices when the machine has more than one, and
// toggles the device type, printing this process's sessions on every
// render endpoint after each step.

#include <juce_audio_devices/juce_audio_devices.h>

#include <audiopolicy.h>
#include <mmdeviceapi.h>

#include <cstdio>
#include <set>
#include <string>

// Releases a COM interface pointer when it leaves scope.
template <typename T>
class ComPtr
{
public:
    ComPtr() = default;

    ~ComPtr()
    {
        if (p != nullptr)
        {
            p->Release();
        }
    }

    ComPtr (const ComPtr&) = delete;
    ComPtr& operator= (const ComPtr&) = delete;

    T** put() { return &p; }
    void** putVoid() { return (void**) &p; }
    T* operator->() const { return p; }

private:
    T* p = nullptr;
};

// Frees a COM task-allocated string when it leaves scope.
class CoTaskString
{
public:
    CoTaskString() = default;
    ~CoTaskString() { CoTaskMemFree (p); }

    CoTaskString (const CoTaskString&) = delete;
    CoTaskString& operator= (const CoTaskString&) = delete;

    LPWSTR* put() { return &p; }

    juce::String toString() const
    {
        return juce::String (juce::CharPointer_UTF16 ((const juce::CharPointer_UTF16::CharType*) p));
    }

private:
    LPWSTR p = nullptr;
};

static const char* stateName (AudioSessionState state)
{
    switch (state)
    {
        case AudioSessionStateActive:   return "active";
        case AudioSessionStateInactive: return "inactive";
        case AudioSessionStateExpired:  return "expired";
        default:                        return "unknown";
    }
}

// Returns one line per audio session belonging to this process on any
// active render endpoint: the session instance identifier (which embeds
// the session GUID) and the session state.
static std::set<std::string> currentSessions()
{
    std::set<std::string> result;

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED (CoCreateInstance (__uuidof (MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof (IMMDeviceEnumerator), enumerator.putVoid())))
    {
        return result;
    }

    ComPtr<IMMDeviceCollection> endpoints;
    if (FAILED (enumerator->EnumAudioEndpoints (eRender, DEVICE_STATE_ACTIVE, endpoints.put())))
    {
        return result;
    }

    UINT endpointCount = 0;
    endpoints->GetCount (&endpointCount);

    for (UINT e = 0; e < endpointCount; ++e)
    {
        ComPtr<IMMDevice> endpoint;
        if (FAILED (endpoints->Item (e, endpoint.put())))
        {
            continue;
        }

        ComPtr<IAudioSessionManager2> manager;
        if (FAILED (endpoint->Activate (__uuidof (IAudioSessionManager2), CLSCTX_ALL,
                                        nullptr, manager.putVoid())))
        {
            continue;
        }

        ComPtr<IAudioSessionEnumerator> sessions;
        if (FAILED (manager->GetSessionEnumerator (sessions.put())))
        {
            continue;
        }

        int count = 0;
        sessions->GetCount (&count);

        for (int i = 0; i < count; ++i)
        {
            ComPtr<IAudioSessionControl> control;
            if (FAILED (sessions->GetSession (i, control.put())))
            {
                continue;
            }

            ComPtr<IAudioSessionControl2> control2;
            if (FAILED (control->QueryInterface (control2.put())))
            {
                continue;
            }

            DWORD pid = 0;
            control2->GetProcessId (&pid);
            if (pid != GetCurrentProcessId())
            {
                continue;
            }

            CoTaskString id;
            if (FAILED (control2->GetSessionInstanceIdentifier (id.put())))
            {
                continue;
            }

            AudioSessionState state = AudioSessionStateInactive;
            control->GetState (&state);
            result.insert ((id.toString() + "  [" + stateName (state) + "]").toStdString());
        }
    }

    return result;
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    // The message thread has COM already; this keeps the call explicit
    // and tolerates every already-initialized result.
    CoInitializeEx (nullptr, COINIT_APARTMENTTHREADED);

    std::set<std::string> everSeen;

    auto report = [&everSeen] (const std::string& when)
    {
        auto sessions = currentSessions();
        std::printf ("%s: %d session(s) for this process across render endpoints\n",
                     when.c_str(), (int) sessions.size());
        for (const auto& line : sessions)
        {
            std::printf ("  %s\n", line.c_str());
            everSeen.insert (line.substr (0, line.find ("  [")));
        }
        std::fflush (stdout);
    };

    report ("before any device is opened");

    juce::AudioDeviceManager manager;
    if (auto error = manager.initialiseWithDefaultDevices (0, 2); error.isNotEmpty())
    {
        std::printf ("could not open a device: %s\n", error.toRawUTF8());
        return 2;
    }

    if (auto* device = manager.getCurrentAudioDevice())
    {
        std::printf ("opened '%s' via '%s'\n",
                     device->getName().toRawUTF8(),
                     device->getTypeName().toRawUTF8());
    }

    report ("after open 1");

    for (int i = 2; i <= 3; ++i)
    {
        manager.closeAudioDevice();
        manager.restartLastAudioDevice();
        report ("after open " + std::to_string (i) + " of the same device");
    }

    auto outputs = manager.getCurrentDeviceTypeObject()->getDeviceNames (false);
    std::printf ("\n%d output device(s) available:\n", (int) outputs.size());
    for (const auto& name : outputs)
    {
        std::printf ("  %s\n", name.toRawUTF8());
    }

    if (outputs.size() >= 2)
    {
        for (int i = 0; i < 4; ++i)
        {
            auto setup = manager.getAudioDeviceSetup();
            setup.outputDeviceName = outputs[i % 2];
            auto error = manager.setAudioDeviceSetup (setup, true);
            report ("after switching to '" + setup.outputDeviceName.toStdString() + "'"
                    + (error.isNotEmpty() ? " (FAILED: " + error.toStdString() + ")" : ""));
        }
    }
    else
    {
        std::printf ("only one output device; skipping the device-switch phase\n");
    }

    // The low-latency WASAPI path (initialiseLowLatencyClient) passes
    // nullptr and joins the endpoint's default session (GUID_NULL);
    // the standard path's garbage GUID puts the same application's
    // audio in a different session, so the mixer shows two rows where
    // a correct implementation shows one.
    manager.setCurrentAudioDeviceType ("Windows Audio (Low Latency Mode)", true);
    report ("\nafter switching the device type to low-latency");

    manager.setCurrentAudioDeviceType ("Windows Audio", true);
    report ("after switching the device type back to standard");

    manager.closeAudioDevice();
    report ("\nafter the device is closed");

    std::printf ("\ndistinct sessions this process created: %d (a correct "
                 "implementation joins the default session of each endpoint "
                 "it opens, GUID_NULL)\n",
                 (int) everSeen.size());
    return 0;
}
