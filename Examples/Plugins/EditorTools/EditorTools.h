#pragma once
#include <memory>
namespace NLS::Core { class IModule; }
namespace NLS::Examples { std::unique_ptr<Core::IModule> CreateEditorTools(); }
