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
	};

	struct TestSettings
	{
		bool rememberGrip;
		bool autoGripSwitch;
		bool sheathOnHip;
		bool allowLeftHand2H{ true };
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
	};
}
