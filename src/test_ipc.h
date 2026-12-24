#pragma once

#include <cstdint>

namespace GripSwitchIPC
{
	inline constexpr const char* kPluginName = "GripSwitch";
	inline constexpr const char* kTestPluginName = "GripSwitchTests";

	enum MessageType : std::uint32_t
	{
		kToggleGrip = 1,
		kSetSettings = 2,
		kQueryState = 3,
		kClearRemembered = 4,
		kSimMenuClick = 5,
		kToggleSheathOnHip = 6,
		kSuppressBackDrawRestore = 7,
	};

	struct TestSettings
	{
		bool rememberGrip;
		bool autoGripSwitch;
		bool sheathOnHip;
		bool allowLeftHand2H{ true };
		bool iedIntegration{ true };
	};

	struct TestState
	{
		std::uint32_t armed;
		std::uint32_t tracked;
		std::int8_t   oarOneHandType;
		bool          autoSwitched;
		float         swingSpeedScale;
		std::uint32_t rememberedCount;
		std::uint32_t leftTracked;
		std::int8_t   leftOarOneHandType;
		float         leftSwingSpeedScale;
		std::uint32_t pendingTasks;      // delayed tasks scheduled but not yet run
		bool          timingWindowOpen;  // a draw/sheathe/locomotion timing window is still open
		bool          iedDetected{ false };
		bool          sdsDetected{ false };
		bool          sds2HLeftEnabled{ false };
		bool          oarIedceHooked{ false };
		bool          iedDrawAnimActive{ false };
	};
}
