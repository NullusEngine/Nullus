#include "UI/Panels/Panel.h"

#include <gtest/gtest.h>

namespace NLS::UI
{
namespace
{
class ModePanel final : public Panel
{
public:
    explicit ModePanel(std::string identity)
        : Panel(MakeSpec(std::move(identity)))
    {
    }

    [[nodiscard]] bool IsLockable() const override { return true; }
    [[nodiscard]] uint32_t GetDataModeCount() const override { return 3u; }
    [[nodiscard]] std::string GetDataModeName(const uint32_t index) const override
    {
        switch (index)
        {
        case 1u: return "Debug";
        case 2u: return "Debug Internal";
        default: return "Normal";
        }
    }

    int lockChanges = 0;
    int modeChanges = 0;
    uint32_t previousMode = 0u;
    uint32_t currentMode = 0u;

private:
    static PanelSpec MakeSpec(std::string identity)
    {
        PanelSpec spec;
        spec.name = identity;
        spec.identity = identity;
        return spec;
    }

    void OnLockChanged(bool /*locked*/) override { ++lockChanges; }
    void OnDataModeChanged(const uint32_t previous, const uint32_t mode) override
    {
        ++modeChanges;
        previousMode = previous;
        currentMode = mode;
    }
};
} // namespace

TEST(PanelDataModeTests, LockChangesNotifyOnceAndKeepTheState)
{
    ModePanel panel("panel");
    EXPECT_TRUE(panel.IsLockable());
    EXPECT_FALSE(panel.IsLocked());
    panel.SetLocked(true);
    EXPECT_TRUE(panel.IsLocked());
    EXPECT_EQ(panel.lockChanges, 1);
    panel.SetLocked(true);
    EXPECT_EQ(panel.lockChanges, 1);
    panel.SetLocked(false);
    EXPECT_FALSE(panel.IsLocked());
    EXPECT_EQ(panel.lockChanges, 2);
}

TEST(PanelDataModeTests, DataModesValidateAndReportTheTransition)
{
    ModePanel panel("panel");
    ASSERT_EQ(panel.GetDataModeCount(), 3u);
    EXPECT_EQ(panel.GetDataModeName(0u), std::string("Normal"));
    EXPECT_EQ(panel.GetDataModeName(1u), std::string("Debug"));
    EXPECT_EQ(panel.GetDataMode(), 0u);

    EXPECT_TRUE(panel.SetDataMode(2u));
    EXPECT_EQ(panel.GetDataMode(), 2u);
    EXPECT_EQ(panel.modeChanges, 1);
    EXPECT_EQ(panel.previousMode, 0u);
    EXPECT_EQ(panel.currentMode, 2u);

    EXPECT_TRUE(panel.SetDataMode(2u));
    EXPECT_EQ(panel.modeChanges, 1);
    EXPECT_FALSE(panel.SetDataMode(3u));
    EXPECT_EQ(panel.GetDataMode(), 2u);
}
} // namespace NLS::UI
