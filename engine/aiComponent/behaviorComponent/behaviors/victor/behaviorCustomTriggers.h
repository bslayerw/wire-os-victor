/**
 * File: behaviorCustomTriggers.h
 *
 * Description: On-robot custom C++ behavior supporting HTTP/ConsoleFunc triggers
 *              (alerts, desk check-in, party mode) and optional autonomous face-greet triggers.
 **/

#ifndef __Engine_AiComponent_BehaviorComponent_Behaviors_BehaviorCustomTriggers__
#define __Engine_AiComponent_BehaviorComponent_Behaviors_BehaviorCustomTriggers__
#pragma once

#include "engine/aiComponent/behaviorComponent/behaviors/iCozmoBehavior.h"
#include "coretech/common/engine/robotTimeStamp.h"

#include <string>

namespace Anki {
namespace Vector {

class BehaviorCustomTriggers : public ICozmoBehavior
{
public:
  virtual ~BehaviorCustomTriggers();

protected:
  friend class BehaviorFactory;
  explicit BehaviorCustomTriggers(const Json::Value& config);

  virtual void GetBehaviorOperationModifiers(BehaviorOperationModifiers& modifiers) const override;
  virtual void GetAllDelegates(std::set<IBehavior*>& delegates) const override;
  virtual void GetBehaviorJsonKeys(std::set<const char*>& expectedKeys) const override;

  virtual bool WantsToBeActivatedBehavior() const override;
  virtual void OnBehaviorActivated() override;
  virtual void OnBehaviorDeactivated() override;
  virtual void BehaviorUpdate() override;

private:
  enum class TriggerMode : uint8_t {
    None = 0,
    Alert,
    DeskCheckIn,
    PartyMode,
  };

  struct DynamicVariables {
    DynamicVariables();
    TriggerMode activeMode = TriggerMode::None;
    float partyEndTime_s = -1.0f;
    bool hasSavedEyeColor = false;
    uint32_t savedEyeColor = 0;
    RobotTimeStamp_t lastFaceCheckTime_ms = 0;
    float lastAutoFaceGreet_s = -10000.0f;
    bool audioPrefsLoaded = false;
    bool audioStartupReapplied = false;
    float audioInitTime_s = -1.0f;
    uint32_t lastAppliedSfxPct = 999;
    uint32_t lastAppliedProcPct = 999;
  };

  void RestoreEyeColorIfSaved();
  void SyncCustomAudioVolumes(float currTime_s);

  DynamicVariables _dVars;
};

} // namespace Vector
} // namespace Anki

#endif // __Engine_AiComponent_BehaviorComponent_Behaviors_BehaviorCustomTriggers__
