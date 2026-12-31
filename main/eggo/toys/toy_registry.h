#pragma once

#include "eggo/toy_base.h"

#include <memory>
#include <vector>

namespace eggo {

// Physics (4)
std::unique_ptr<ToyBase> CreateSoftJellyToy();
std::unique_ptr<ToyBase> CreateMarbleMazeToy();
std::unique_ptr<ToyBase> CreateZenSandToy();
std::unique_ptr<ToyBase> CreateDiceBoxToy();

// Fidget & Music (4)
std::unique_ptr<ToyBase> CreateBubbleWrapToy();
std::unique_ptr<ToyBase> CreateMechKeyToy();
std::unique_ptr<ToyBase> CreateRatchetDialToy();
std::unique_ptr<ToyBase> CreateBeatPadToy();

// Calm (3)
std::unique_ptr<ToyBase> CreateBoxBreathingToy();
std::unique_ptr<ToyBase> CreateCandleToy();
std::unique_ptr<ToyBase> CreateRainWindowToy();

// Utility (8)
std::unique_ptr<ToyBase> CreateLiquidPomodoroToy();
std::unique_ptr<ToyBase> CreateDecisionWheelToy();
std::unique_ptr<ToyBase> CreateBubbleLevelToy();
std::unique_ptr<ToyBase> CreateImuCalToy();
std::unique_ptr<ToyBase> CreateStopwatchToy();
std::unique_ptr<ToyBase> CreateTimerToy();
std::unique_ptr<ToyBase> CreateCounterToy();
std::unique_ptr<ToyBase> CreateHourglassToy();

// Game (3)
std::unique_ptr<ToyBase> CreateWaterRingToy();
std::unique_ptr<ToyBase> CreateGravityCatchToy();
std::unique_ptr<ToyBase> CreatePoolToy();

// Creative & Control Center (3)
std::unique_ptr<ToyBase> CreateControlCenterToy();
std::unique_ptr<ToyBase> CreateFluidAuroraToy();
std::unique_ptr<ToyBase> CreateWoodenFishToy();

// Arcade & Puzzle Suite (7)
std::unique_ptr<ToyBase> CreateWhackMoleToy();
std::unique_ptr<ToyBase> CreateGame2048Toy();
std::unique_ptr<ToyBase> CreateDungeon9Toy();
std::unique_ptr<ToyBase> CreateLockPickToy();
std::unique_ptr<ToyBase> CreateLightsOutToy();
std::unique_ptr<ToyBase> CreateSimonSaysToy();
std::unique_ptr<ToyBase> CreateBopItToy();

inline std::vector<std::unique_ptr<ToyBase>> CreateAllToys() {
    std::vector<std::unique_ptr<ToyBase>> toys;
    toys.reserve(32);
    toys.push_back(CreateSoftJellyToy());
    toys.push_back(CreateMarbleMazeToy());
    toys.push_back(CreateZenSandToy());
    toys.push_back(CreateDiceBoxToy());
    toys.push_back(CreateBubbleWrapToy());
    toys.push_back(CreateMechKeyToy());
    toys.push_back(CreateRatchetDialToy());
    toys.push_back(CreateBeatPadToy());
    toys.push_back(CreateControlCenterToy());
    toys.push_back(CreateFluidAuroraToy());
    toys.push_back(CreateWoodenFishToy());
    toys.push_back(CreateBoxBreathingToy());
    toys.push_back(CreateCandleToy());
    toys.push_back(CreateRainWindowToy());
    toys.push_back(CreateLiquidPomodoroToy());
    toys.push_back(CreateDecisionWheelToy());
    toys.push_back(CreateBubbleLevelToy());
    toys.push_back(CreateImuCalToy());
    toys.push_back(CreateStopwatchToy());
    toys.push_back(CreateTimerToy());
    toys.push_back(CreateCounterToy());
    toys.push_back(CreateHourglassToy());
    toys.push_back(CreateWaterRingToy());
    toys.push_back(CreateGravityCatchToy());
    toys.push_back(CreatePoolToy());
    toys.push_back(CreateWhackMoleToy());
    toys.push_back(CreateGame2048Toy());
    toys.push_back(CreateDungeon9Toy());
    toys.push_back(CreateLockPickToy());
    toys.push_back(CreateLightsOutToy());
    toys.push_back(CreateSimonSaysToy());
    toys.push_back(CreateBopItToy());
    return toys;
}

}  // namespace eggo
