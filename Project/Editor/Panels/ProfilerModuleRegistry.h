#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace NLS::Editor
{
class EditorPrefs;

// One profiler module entry: a named, orderable, enable-able unit the panel
// can activate. Built-in modules wrap the panel's scope views (CPU/GPU/
// Bottlenecks/FileIO); counter modules (the built-in Rendering counters and
// user-created dynamic modules) chart one counter category across frames.
struct ProfilerModuleEntry
{
    std::string id;
    std::string displayName;
    // Counter category for counter-driven modules; empty for scope views.
    std::string counterCategory;
    int order = 0;
    bool enabled = true;
    bool dynamic = false;
};

// Data-driven registry of profiler modules: modules are
// declared here (built-ins) or created by the user in the Module Editor
// (dynamic counter modules), ordered, enable/disable-able, and persisted
// through EditorPrefs so the panel and the editor window agree on the set.
class ProfilerModuleRegistry
{
public:
    static ProfilerModuleRegistry& Instance();

    [[nodiscard]] const std::vector<ProfilerModuleEntry>& Modules() const { return m_modules; }
    [[nodiscard]] const ProfilerModuleEntry* Find(const std::string& id) const;
    [[nodiscard]] bool IsEnabled(const std::string& id) const;
    // Changes whenever the module list, order or enabled flags change, so a
    // retained content tree can tell whether its module charts are stale.
    [[nodiscard]] uint64_t GetRevision() const { return m_revision; }

    /**
     * @brief Exposes a measured category once and preserves saved module settings.
     * @param category Runtime counter category.
     */
    void ObserveCategory(const std::string& category);
    void SetEnabled(const std::string& id, bool enabled);
    // Moves a module one step toward the front (direction -1) or back (+1).
    void Move(const std::string& id, int direction);
    // Creates a dynamic counter module; returns its id, or empty when the
    // name/category is unusable. Duplicate names get a numeric suffix.
    std::string AddDynamicModule(const std::string& displayName, const std::string& counterCategory);
    bool RemoveDynamicModule(const std::string& id);
    void ResetDefaults();

    void Load();
    void Save() const;
    void LoadFrom(EditorPrefs& prefs);
    void SaveTo(EditorPrefs& prefs) const;
    void ResetForTesting();

private:
    ProfilerModuleRegistry();
    void SortByOrder();
    void TouchRevision() { ++m_revision; }

    std::vector<ProfilerModuleEntry> m_modules;
    // Saving is enabled by Load/LoadFrom (production startup); isolated uses
    // and tests mutate freely without touching the on-disk preferences.
    bool m_prefsEnabled = false;
    uint64_t m_revision = 1u;
};
}
