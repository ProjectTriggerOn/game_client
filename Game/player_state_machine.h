#pragma once
#include <string>
#include <unordered_map>

#include "animator.h"
#include "net_common.h"

enum class PlayerState
{
	IDLE,
	WALKING,
	RUNNING,
};

enum class WeaponState
{
	HIP,
	HIP_FIRING,
	ADS_FIRING,
	ADS_IN,
	ADS_OUT,
	ADS,
	RELOADING,
	RELOADING_OUT_OF_AMMO,
	INSPECTING,
	TAKING_OUT,
};

const char* PlayerStateToString(PlayerState state);
const char* WeaponStateToString(WeaponState state);

struct AnimConfig
{
	int   animIndex;
	bool  loop;
	float blendTime;
};

// A one-shot animation past progressThreshold moves the weapon state to nextState.
struct AutoTransition
{
	float       progressThreshold;
	WeaponState nextState;
	bool        requireNotBlending;  // extra condition: only transition when not blending
};

class PlayerStateMachine
{

private:
	PlayerState m_PlayerState;
	WeaponState m_WeaponState;

	// Populated once in the constructor.
	std::unordered_map<PlayerState, AnimConfig>     m_PlayerAnimTable;
	std::unordered_map<WeaponState, AnimConfig>     m_WeaponAnimTable;
	std::unordered_map<WeaponState, AutoTransition> m_AutoTransitions;

	void BuildTables();

	// Drives the RELOADING* -> HIP transition.
	double m_StateTimer = 0.0;
	bool   m_ReloadJustCompleted = false;

public:
	PlayerStateMachine();
	~PlayerStateMachine() = default;

	void SetPlayerState(PlayerState state);
	PlayerState GetPlayerState() const;
	void SetWeaponState(WeaponState state);
	WeaponState GetWeaponState() const;

	// True once per reload that completed naturally (not on an interrupt).
	bool ConsumeReloadCompleted();

	void Update(double elapsed_time, Animator* animator);
};