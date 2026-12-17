// Shared fixtures for the UI Designer edit tests.
//
// Rebuilt from the original UIDocumentDesignerTestSupport.h, which also carried ImGui fixtures
// (ScopedImGuiContext, RenderFrame). ImGui has been removed from this tree, so including that header
// is impossible -- and those two fixtures were not used by the tests that remain. What is kept here
// is the temp-directory and undo-service scaffolding, which does not need ImGui at all.
//
// ScopedUndoService names NLS::Editor::EditorUndoService, not NLS::Editor::Undo::EditorUndoService:
// the Undo level was flattened into NLS::Editor.

#pragma once

#include <filesystem>
#include <fstream>
#include <string>

#include <Guid.h>
#include <ServiceLocator.h>

#include "Undo/EditorUndoService.h"

namespace NLS::Editor::UIToolsTest
{
    class ScopedDocumentDirectory final
    {
    public:
        ScopedDocumentDirectory()
            : m_path(std::filesystem::temp_directory_path() /
                ("NullusUIDesignerPanel_" + NLS::Guid::New().ToString()))
        {
            std::error_code error;
            std::filesystem::create_directories(m_path, error);
            m_created = !error;
        }

        ~ScopedDocumentDirectory()
        {
            std::error_code error;
            std::filesystem::remove_all(m_path, error);
        }

        [[nodiscard]] bool WasCreated() const { return m_created; }

        [[nodiscard]] std::filesystem::path Write(
            const std::filesystem::path& relativePath,
            const std::string& contents) const
        {
            const auto path = m_path / relativePath;
            std::error_code error;
            std::filesystem::create_directories(path.parent_path(), error);
            std::ofstream output(path, std::ios::binary | std::ios::trunc);
            output << contents;
            return path;
        }

        [[nodiscard]] const std::filesystem::path& GetPath() const { return m_path; }

    private:
        std::filesystem::path m_path;
        bool m_created = false;
    };

    class ScopedUndoService final
    {
    public:
        ScopedUndoService()
        {
            NLS::Core::ServiceLocator::Remove<NLS::Editor::EditorUndoService>();
            NLS::Core::ServiceLocator::Provide(m_service);
        }

        ~ScopedUndoService()
        {
            NLS::Core::ServiceLocator::Remove<NLS::Editor::EditorUndoService>();
        }

        [[nodiscard]] NLS::Editor::EditorUndoService& Get() { return m_service; }

    private:
        NLS::Editor::EditorUndoService m_service;
    };
}
