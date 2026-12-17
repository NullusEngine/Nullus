#pragma once
#include "ModuleServices.h"
#include "TaskGraph/TaskGraphSystem.h"

namespace NLS::Core
{
inline void InstallTaskGraphExtensionScheduler()
{
    if (!ServiceLocator::Contains<ExtensionRegistry>()) return;
    ServiceLocator::Get<ExtensionRegistry>().SetRequestScheduler([](std::function<void()> work) {
        using namespace NLS::Base;
        if (!IsGlobalTaskGraphStarted()) return false;
        auto& graph=GetGlobalTaskGraph();
        if (!graph.IsNamedThreadRegistered(NamedThread::Game)) return false;
        TaskDesc task; task.function=std::move(work); task.targetThread=NamedThread::Game;
        task.priority=TaskPriority::High; task.debugName="Plugin host request";
        return graph.SubmitTracked(std::move(task)).handle.IsValid();
    });
}
}
