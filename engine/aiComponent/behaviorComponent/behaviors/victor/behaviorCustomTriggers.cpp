/**
 * File: behaviorCustomTriggers.cpp
 *
 * Description: On-robot custom C++ behavior supporting HTTP/ConsoleFunc triggers
 *              (alerts, desk check-in, party mode) and optional autonomous face-greet triggers.
 **/

#include "engine/aiComponent/behaviorComponent/behaviors/victor/behaviorCustomTriggers.h"

#include "clad/types/animationTrigger.h"
#include "coretech/common/engine/utils/timer.h"
#include "engine/actions/animActions.h"
#include "engine/actions/basicActions.h"
#include "engine/actions/sayTextAction.h"
#include "engine/aiComponent/behaviorComponent/behaviorExternalInterface/beiRobotInfo.h"
#include "engine/components/settingsManager.h"
#include "engine/faceWorld.h"
#include "proto/external_interface/settings.pb.h"
#include "util/console/consoleInterface.h"
#include "util/logging/logging.h"

#include <algorithm>
#include <atomic>
#include <mutex>

#define LOG_CHANNEL "VectorMods"

namespace Anki {
namespace Vector {

namespace {

enum class QueuedMode : uint8_t {
  None = 0,
  Alert,
  DeskCheckIn,
  PartyMode,
};

struct PendingTriggerRequest {
  QueuedMode mode = QueuedMode::None;
  int level = 0;
  int durationSec = 8;
  std::string message;
};

std::mutex sTriggerMutex;
PendingTriggerRequest sPendingTrigger;
std::atomic<bool> sStopRequested{false};

CONSOLE_VAR(bool, CustomTriggers_AutoFaceGreet, "VectorMods", false);
CONSOLE_VAR_RANGED(uint32_t, CustomTriggers_FaceGreetCooldownSec, "VectorMods", 300, 15, 3600);

void QueueTrigger(QueuedMode mode, int level, int durationSec, const char* message)
{
  std::lock_guard<std::mutex> lock(sTriggerMutex);
  sPendingTrigger.mode = mode;
  sPendingTrigger.level = level;
  sPendingTrigger.durationSec = std::max(3, std::min(30, durationSec));
  std::string msg = (message != nullptr) ? std::string(message) : std::string();
  // Anki CONSOLE_FUNC tokenizes args on spaces (VIC-4364): decode '_' back to spaces.
  std::replace(msg.begin(), msg.end(), '_', ' ');
  sPendingTrigger.message = std::move(msg);
  sStopRequested.store(false, std::memory_order_release);
}

void TriggerAlert(ConsoleFunctionContextRef context)
{
  const int level = ConsoleArg_GetOptional_Int(context, "level", 1);
  const char* msg = ConsoleArg_GetOptional_String(context, "message", "Heads up! You have an alert.");
  QueueTrigger(QueuedMode::Alert, level, 0, msg);
  context->channel->WriteLog("Queued VectorMods Alert (level=%d): %s", level, msg ? msg : "");
}

void TriggerDeskCheckIn(ConsoleFunctionContextRef context)
{
  const char* greeting = ConsoleArg_GetOptional_String(context, "greeting", "Hey there! Just checking in.");
  QueueTrigger(QueuedMode::DeskCheckIn, 0, 0, greeting);
  context->channel->WriteLog("Queued VectorMods DeskCheckIn: %s", greeting ? greeting : "");
}

void TriggerPartyMode(ConsoleFunctionContextRef context)
{
  const int durationSec = ConsoleArg_GetOptional_Int(context, "durationSec", 8);
  const char* msg = ConsoleArg_GetOptional_String(context, "message", "Party time!");
  QueueTrigger(QueuedMode::PartyMode, 0, durationSec, msg);
  context->channel->WriteLog("Queued VectorMods PartyMode (durationSec=%d)", durationSec);
}

void TriggerCustomBehaviorStop(ConsoleFunctionContextRef context)
{
  {
    std::lock_guard<std::mutex> lock(sTriggerMutex);
    sPendingTrigger = PendingTriggerRequest{};
  }
  sStopRequested.store(true, std::memory_order_release);
  context->channel->WriteLog("Requested stop for VectorMods CustomTriggers");
}

CONSOLE_FUNC(TriggerAlert, "VectorMods", optional int level, optional const char* message);
CONSOLE_FUNC(TriggerDeskCheckIn, "VectorMods", optional const char* greeting);
CONSOLE_FUNC(TriggerPartyMode, "VectorMods", optional int durationSec, optional const char* message);
CONSOLE_FUNC(TriggerCustomBehaviorStop, "VectorMods");

} // namespace

BehaviorCustomTriggers::DynamicVariables::DynamicVariables()
{
}

BehaviorCustomTriggers::BehaviorCustomTriggers(const Json::Value& config)
  : ICozmoBehavior(config)
{
}

BehaviorCustomTriggers::~BehaviorCustomTriggers()
{
}

void BehaviorCustomTriggers::GetBehaviorOperationModifiers(BehaviorOperationModifiers& modifiers) const
{
  modifiers.wantsToBeActivatedWhenOnCharger = true;
  modifiers.wantsToBeActivatedWhenCarryingObject = true;
  modifiers.wantsToBeActivatedWhenOffTreads = true;
  modifiers.behaviorAlwaysDelegates = false;
}

void BehaviorCustomTriggers::GetAllDelegates(std::set<IBehavior*>& delegates) const
{
}

void BehaviorCustomTriggers::GetBehaviorJsonKeys(std::set<const char*>& expectedKeys) const
{
}

bool BehaviorCustomTriggers::WantsToBeActivatedBehavior() const
{
  std::lock_guard<std::mutex> lock(sTriggerMutex);
  return sPendingTrigger.mode != QueuedMode::None;
}

void BehaviorCustomTriggers::RestoreEyeColorIfSaved()
{
  if (!_dVars.hasSavedEyeColor) {
    return;
  }
  _dVars.hasSavedEyeColor = false;
  auto& settings = GetBEI().GetSettingsManager();
  bool ignored = false;
  settings.SetRobotEyeColorSetting(Json::Value(_dVars.savedEyeColor), false, ignored);
}

void BehaviorCustomTriggers::OnBehaviorActivated()
{
  PendingTriggerRequest req;
  {
    std::lock_guard<std::mutex> lock(sTriggerMutex);
    req = sPendingTrigger;
    sPendingTrigger = PendingTriggerRequest{};
  }
  sStopRequested.store(false, std::memory_order_release);

  _dVars.activeMode = TriggerMode::None;
  _dVars.partyEndTime_s = -1.0f;
  _dVars.hasSavedEyeColor = false;

  const float currTime_s = BaseStationTimer::getInstance()->GetCurrentTimeInSeconds();

  switch (req.mode) {
    case QueuedMode::Alert: {
      _dVars.activeMode = TriggerMode::Alert;
      AnimationTrigger anim = AnimationTrigger::GreetAfterLongTime;
      if (req.level <= 0) {
        anim = AnimationTrigger::ObservingLookUp;
      } else if (req.level >= 2) {
        anim = AnimationTrigger::TimerRing;
      }
      const std::string speakText = req.message.empty() ? "Heads up! You have an alert." : req.message;
      LOG_INFO("BehaviorCustomTriggers.Alert", "Activating alert level=%d msg=%s", req.level, speakText.c_str());

      auto* animAction = new TriggerLiftSafeAnimationAction(anim);
      DelegateIfInControl(animAction, [this, speakText]() {
        auto* sayAction = new SayTextAction(speakText, SayTextAction::AudioTtsProcessingStyle::Default_Processed);
        DelegateIfInControl(sayAction, [this]() {
          CancelSelf();
        });
      });
      break;
    }

    case QueuedMode::DeskCheckIn: {
      _dVars.activeMode = TriggerMode::DeskCheckIn;
      const std::string greeting = req.message.empty() ? "Hey there! Just checking in." : req.message;
      LOG_INFO("BehaviorCustomTriggers.DeskCheckIn", "Activating check-in msg=%s", greeting.c_str());

      auto* lookUpAction = new MoveHeadToAngleAction(DEG_TO_RAD(25.f));
      DelegateIfInControl(lookUpAction, [this, greeting]() {
        auto* greetAnim = new TriggerLiftSafeAnimationAction(AnimationTrigger::GreetAfterLongTime);
        DelegateIfInControl(greetAnim, [this, greeting]() {
          auto* sayAction = new SayTextAction(greeting, SayTextAction::AudioTtsProcessingStyle::Default_Processed);
          DelegateIfInControl(sayAction, [this]() {
            CancelSelf();
          });
        });
      });
      break;
    }

    case QueuedMode::PartyMode: {
      _dVars.activeMode = TriggerMode::PartyMode;
      const int dur = std::max(3, std::min(30, req.durationSec));
      const std::string msg = req.message.empty() ? "Party time!" : req.message;
      _dVars.partyEndTime_s = currTime_s + static_cast<float>(dur);

      auto& settings = GetBEI().GetSettingsManager();
      _dVars.savedEyeColor = settings.GetRobotSettingAsUInt(external_interface::RobotSetting::eye_color);
      _dVars.hasSavedEyeColor = true;
      bool ignored = false;
      settings.SetRobotEyeColorSetting(
        Json::Value(static_cast<uint32_t>(external_interface::EyeColor::RAINBOW_EYES)),
        false,
        ignored
      );
      LOG_INFO("BehaviorCustomTriggers.PartyMode", "Activating party mode for %ds (saved eye=%u)", dur, _dVars.savedEyeColor);

      auto* happyAnim = new TriggerLiftSafeAnimationAction(AnimationTrigger::OnboardingReactToFaceHappy);
      DelegateIfInControl(happyAnim, [this, msg]() {
        auto* sayAction = new SayTextAction(msg, SayTextAction::AudioTtsProcessingStyle::Default_Processed);
        DelegateIfInControl(sayAction);
      });
      break;
    }

    case QueuedMode::None:
    default:
      CancelSelf();
      break;
  }
}

void BehaviorCustomTriggers::OnBehaviorDeactivated()
{
  RestoreEyeColorIfSaved();
  _dVars.activeMode = TriggerMode::None;
  _dVars.partyEndTime_s = -1.0f;
}

void BehaviorCustomTriggers::BehaviorUpdate()
{
  const float currTime_s = BaseStationTimer::getInstance()->GetCurrentTimeInSeconds();

  if (IsActivated()) {
    if (sStopRequested.exchange(false, std::memory_order_acq_rel)) {
      CancelSelf();
      return;
    }
    if (_dVars.activeMode == TriggerMode::PartyMode &&
        _dVars.partyEndTime_s > 0.0f &&
        currTime_s >= _dVars.partyEndTime_s &&
        !IsControlDelegated()) {
      CancelSelf();
      return;
    }
    return;
  }

  // Optional autonomous on-robot face greeting trigger (zero server round-trip)
  if (CustomTriggers_AutoFaceGreet) {
    const float cooldown_s = static_cast<float>(CustomTriggers_FaceGreetCooldownSec);
    if ((currTime_s - _dVars.lastAutoFaceGreet_s) >= cooldown_s) {
      const auto& faceWorld = GetBEI().GetFaceWorld();
      const auto faceIds = faceWorld.GetFaceIDs(_dVars.lastFaceCheckTime_ms, true);
      const RobotTimeStamp_t latestImgTime = GetBEI().GetRobotInfo().GetLastImageTimeStamp();
      if (latestImgTime > _dVars.lastFaceCheckTime_ms) {
        _dVars.lastFaceCheckTime_ms = latestImgTime;
      }
      for (const auto& faceId : faceIds) {
        const auto* face = faceWorld.GetFace(faceId);
        if (face != nullptr && !face->GetName().empty()) {
          _dVars.lastAutoFaceGreet_s = currTime_s;
          const std::string greeting = "Hey " + face->GetName() + "! Good to see you.";
          QueueTrigger(QueuedMode::DeskCheckIn, 0, 0, greeting.c_str());
          break;
        }
      }
    }
  }
}

} // namespace Vector
} // namespace Anki
