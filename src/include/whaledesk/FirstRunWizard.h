#pragma once

#include <windows.h>

#include <string_view>

namespace whaledesk::onboarding {

struct FirstRunWizardResult {
    bool completed{false};
    bool openControlCenter{false};
};

bool NeedsOnboarding();
void MarkOnboardingCompleted(std::wstring_view qualityPreset = L"medium");
FirstRunWizardResult ShowFirstRunWizard(HINSTANCE instance, HWND owner, bool forceShow = false);

} // namespace whaledesk::onboarding
