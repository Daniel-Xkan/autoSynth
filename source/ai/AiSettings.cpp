#if defined(__APPLE__)
 #include <Security/Security.h>
#endif

#include "ai/AiSettings.h"

namespace autosynth::ai
{

juce::File AiSettings::defaultFile()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
        .getChildFile ("Application Support/autoSynth/ai-settings.json");
}

juce::var AiSettings::toVar() const
{
    return makeObject ({ { "provider", provider.kind },
                         { "model", provider.model },
                         { "base_url", provider.baseUrl },
                         { "timeout_seconds", provider.timeoutSeconds },
                         { "max_retries", provider.maxRetries },
                         { "anthropic_version", provider.anthropicVersion },
                         { "effort", provider.effort },
                         { "refusal_fallback", provider.refusalFallback },
                         { "max_tool_rounds", maxToolRounds },
                         { "listen", listen },
                         { "listen_rounds", listenRounds } });
}

AiSettings AiSettings::fromVar (const juce::var& v)
{
    AiSettings s;
    auto& p = s.provider;
    p.kind = v.getProperty ("provider", p.kind).toString();
    p.model = v.getProperty ("model", p.model).toString();
    p.baseUrl = v.getProperty ("base_url", p.baseUrl).toString();
    p.timeoutSeconds = juce::jlimit (5, 600, (int) v.getProperty ("timeout_seconds", p.timeoutSeconds));
    p.maxRetries = juce::jlimit (0, 10, (int) v.getProperty ("max_retries", p.maxRetries));
    p.anthropicVersion = v.getProperty ("anthropic_version", p.anthropicVersion).toString();
    p.effort = v.getProperty ("effort", p.effort).toString();
    p.refusalFallback = (bool) v.getProperty ("refusal_fallback", p.refusalFallback);
    s.maxToolRounds = juce::jlimit (1, 50, (int) v.getProperty ("max_tool_rounds", s.maxToolRounds));
    s.listen = (bool) v.getProperty ("listen", s.listen);
    s.listenRounds = juce::jlimit (0, 10, (int) v.getProperty ("listen_rounds", s.listenRounds));
    return s;
}

AiSettings AiSettings::load (const juce::File& file)
{
    if (! file.existsAsFile())
        return {};
    return fromVar (juce::JSON::parse (file.loadFileAsString()));
}

bool AiSettings::save (const juce::File& file) const
{
    file.getParentDirectory().createDirectory();
    return file.replaceWithText (juce::JSON::toString (toVar()) + "\n");
}

//==============================================================================
namespace keystore
{

juce::String envVarFor (const juce::String& kind)
{
    if (kind == "claude")
        return "ANTHROPIC_API_KEY";
    if (kind == "openai")
        return "OPENAI_API_KEY";
    return {};
}

juce::String resolveApiKey (const juce::String& kind, Source* source)
{
    if (source != nullptr)
        *source = Source::None;
    const auto var = envVarFor (kind);
    if (var.isNotEmpty())
    {
        const auto env = juce::SystemStats::getEnvironmentVariable (var, {}).trim();
        if (env.isNotEmpty())
        {
            if (source != nullptr)
                *source = Source::Environment;
            return env;
        }
    }
    const auto stored = loadKey (kind);
    if (stored.isNotEmpty() && source != nullptr)
        *source = Source::Keychain;
    return stored;
}

#if defined(__APPLE__)
namespace
{
struct CF
{
    CFTypeRef ref = nullptr;
    explicit CF (CFTypeRef r) : ref (r) {}
    ~CF()
    {
        if (ref != nullptr)
            CFRelease (ref);
    }
    CF (const CF&) = delete;
    CF& operator= (const CF&) = delete;
};

CFStringRef cfString (const juce::String& s)
{
    return CFStringCreateWithCString (kCFAllocatorDefault, s.toRawUTF8(), kCFStringEncodingUTF8);
}

CFMutableDictionaryRef baseQuery (const juce::String& service, const juce::String& account, CF& serviceRef, CF& accountRef)
{
    serviceRef.ref = cfString (service);
    accountRef.ref = cfString (account);
    auto* q = CFDictionaryCreateMutable (kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue (q, kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue (q, kSecAttrService, serviceRef.ref);
    CFDictionarySetValue (q, kSecAttrAccount, accountRef.ref);
    return q;
}
} // namespace

bool storeKey (const juce::String& account, const juce::String& key, juce::String& error, const juce::String& service)
{
    deleteKey (account, service);
    CF s (nullptr), a (nullptr);
    CF query (baseQuery (service, account, s, a));
    const auto utf8 = key.toStdString();
    CF data (CFDataCreate (kCFAllocatorDefault, reinterpret_cast<const UInt8*> (utf8.data()), (CFIndex) utf8.size()));
    CFDictionarySetValue ((CFMutableDictionaryRef) query.ref, kSecValueData, data.ref);
    CF label (cfString ("autoSynth AI API key (" + account + ")"));
    CFDictionarySetValue ((CFMutableDictionaryRef) query.ref, kSecAttrLabel, label.ref);
    const OSStatus st = SecItemAdd ((CFDictionaryRef) query.ref, nullptr);
    if (st != errSecSuccess)
    {
        error = "Keychain error " + juce::String ((int) st);
        if (CF msg (SecCopyErrorMessageString (st, nullptr)); msg.ref != nullptr)
            error << ": " << juce::String::fromCFString ((CFStringRef) msg.ref);
        return false;
    }
    return true;
}

juce::String loadKey (const juce::String& account, const juce::String& service)
{
    CF s (nullptr), a (nullptr);
    CF query (baseQuery (service, account, s, a));
    CFDictionarySetValue ((CFMutableDictionaryRef) query.ref, kSecReturnData, kCFBooleanTrue);
    CFDictionarySetValue ((CFMutableDictionaryRef) query.ref, kSecMatchLimit, kSecMatchLimitOne);
    CFTypeRef result = nullptr;
    if (SecItemCopyMatching ((CFDictionaryRef) query.ref, &result) != errSecSuccess || result == nullptr)
        return {};
    CF data (result);
    auto* d = (CFDataRef) data.ref;
    return juce::String::fromUTF8 (reinterpret_cast<const char*> (CFDataGetBytePtr (d)), (int) CFDataGetLength (d)).trim();
}

bool deleteKey (const juce::String& account, const juce::String& service)
{
    CF s (nullptr), a (nullptr);
    CF query (baseQuery (service, account, s, a));
    return SecItemDelete ((CFDictionaryRef) query.ref) == errSecSuccess;
}
#else
bool storeKey (const juce::String&, const juce::String&, juce::String& error, const juce::String&)
{
    error = "Keychain storage is only available on macOS; set the environment variable instead.";
    return false;
}
juce::String loadKey (const juce::String&, const juce::String&) { return {}; }
bool deleteKey (const juce::String&, const juce::String&) { return false; }
#endif

} // namespace keystore

} // namespace autosynth::ai
