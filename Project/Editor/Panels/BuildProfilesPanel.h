#pragma once

#include <UI/Panels/Panel.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "Build/BuildProfileIO.h"
#include "Build/BuildReport.h"
#include "Properties/SourcePropertyDocument.h"
#include <unordered_map>

namespace NLS::Editor
{
// Dedicated build configuration panel. Profiles are edited as project data
// (BuildProfiles.json) and saved atomically; the existing Build menu entries
// run the same packaging pipeline through NullusBuild.
class BuildProfilesPanel final : public UI::Panel
{
public:
    BuildProfilesPanel(const std::string& title, bool opened);
    bool IsOpen() const { return IsOpened(); }
    /// @brief Tracks profile edits restored through the shared undo service.
    void PrepareContent() override;
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override;

    // Reloads BuildProfiles.json from disk. Called when the panel opens and
    // after a build finishes.
    void ReloadProfiles();

    // Exposed for tests: the panel never writes an invalid document.
    static bool ValidateForSave(
        const NLS::Build::BuildProfilesDocument& document,
        std::vector<NLS::Build::BuildDiagnostic>& diagnostics);

protected:
    void OnOpenChanged(bool opened) override;

private:
    void LoadLastReport();
    void AddProfile();
    void EditProfile(const std::string& id, const std::function<void(Build::BuildProfile&)>& edit);
    bool SaveProfiles();

    std::filesystem::path GetProfilesPath() const;
    std::filesystem::path GetProjectRoot() const;

    NLS::Build::BuildProfilesDocument m_document;
    std::vector<NLS::Build::BuildDiagnostic> m_diagnostics;
    std::vector<std::string> m_profileIds;
    std::string m_selectedProfileId;
    std::string m_newProfileId;
    std::string m_statusMessage;
    NLS::Build::BuildReport m_lastReport;
    bool m_hasLastReport = false;
    bool m_dirty = false;
    std::unordered_map<std::string,std::unique_ptr<SourcePropertyDocument>> m_profileDocuments;
};
} // namespace NLS::Editor
