#include "UI/Controls/IdFields.h"

namespace NLS::UI
{
Hash128Field::Hash128Field(std::string name, const NLS::Guid nodeGuid)
    : TextField(std::move(name), nodeGuid)
{
    AddClass("hash128-field");
}

void Hash128Field::SetHashValue(std::string value)
{
    SetText(std::move(value));
}

GUIDField::GUIDField(std::string name, const NLS::Guid nodeGuid)
    : TextField(std::move(name), nodeGuid)
{
    AddClass("guid-field");
}

void GUIDField::SetGuidValue(std::string value)
{
    SetText(std::move(value));
}

EntityIdField::EntityIdField(std::string name, const NLS::Guid nodeGuid)
    : TextField(std::move(name), nodeGuid)
{
    AddClass("entity-id-field");
}

void EntityIdField::SetEntityValue(std::string value)
{
    SetText(std::move(value));
}
}
