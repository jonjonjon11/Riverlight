#pragma once

#include "RiverlightGameMode.h"
#include "RiverlightTrackedHandStrike.h"
#include "RiverlightFlightSurveyor.generated.h"

class UAnimSequence;
class UAnimMontage;
class ARiverlightNeonBattleDirector;
class URiverlightTrackedXR;
class UHapticFeedbackEffect_Curve;
class UPrimitiveComponent;
enum class ERiverlightNeonWeapon : uint8;

UCLASS()
class ARiverlightFlightSurveyor : public ARiverlightSurveyor
{
    GENERATED_BODY()

public:
    static constexpr double BrakeDecelerationMps2 = 72.0;

    ARiverlightFlightSurveyor();
    virtual void Tick(float DeltaSeconds) override;
    virtual void CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult) override;

    void FlightAxisForward(float Value);
    void FlightAxisRight(float Value);
    void SetClimbHeld(bool bHeld);
    void SetDescentHeld(bool bHeld);
    void SetBoostHeld(bool bHeld);
    void SetBrakeHeld(bool bHeld);
    void ToggleFlight();
    void ResetFlight();
    void ClearFlightInput();
    void UseSparringCamera() { bSparringCamera = true; }
    static FRotator GetNeonLaunchFacing() { return FRotator(0, 49, 0); }
    void UseNeonBattleFlight(ARiverlightNeonBattleDirector& Director, ARiverlightSkyCombat& Combat);
    void EnableNeonXR(ARiverlightSkyCombat& Combat);
    bool IsNeonXRActive() const;
    bool IsNeonXRRequested() const { return bNeonXRRequested; }
    void PressNeonXRPrimary(FKey Key);
    void ReleaseNeonXRPrimary(FKey Key);
    int32 GetNeonXRChiPercent() const;
    FVector GetNeonCombatAim() const;
    FString GetNeonXRStatus() const;
    int32 GetNeonHostileImpactPercent() const;
    void PulseNeonBattleCamera(float Amount);
    void ApplyNeonBattleLaunch(const FVector& WorldVelocity, float Seconds);
    bool IsNeonBattleLaunched() const { return NeonLaunchRemaining > 0.f; }
    bool CanUseNeonBoostKick(const FVector& Aim) const;
    void RequestNeonJump();
    bool IsNeonVaulting() const { return NeonVault.IsSet(); }
    bool IsNeonLedgeTraversing() const { return NeonLedge.IsSet(); }
    bool IsNeonMantling() const;
    bool CanQueueNeonTraversalStrike() const;
    void CancelNeonTraversal();
    bool IsNeonWallRunning() const { return NeonWallRunRemaining > 0.f; }
    bool TryExitNeonWallRunWithKick(const FVector& View, FVector& StrikeAim);
    bool TryBeginNeonPursuit(ERiverlightNeonWeapon Weapon);
    bool TrySetNeonRoofLandingGuard(bool bHeld);
    bool HasNeonPursuitRoom(const FVector& Start, const FVector& End) const;
    bool HasNeonGroundStepSupport(const FVector& To) const;
    bool IsNeonPursuing() const { return NeonPursuitRemaining > 0.f; }
    bool TryNeonSidestep(int32 Side);
    bool IsNeonSidestepping() const { return NeonSidestep.IsSet(); }
    const TCHAR* GetNeonTraversalCue() const;
    void RefreshNeonGroundSupport();
    bool ReachedNeonPursuitRange() const { return bReachedNeonPursuitRange; }
    void CancelNeonPursuit();

    bool IsInFlight() const { return bInFlight; }
    bool CanTravel() const;
    bool HasLandedOnFarSide() const { return bLandedOnFarSide; }
    void AcceptVehicleLanding(bool bReachedFarShore);
    double GetAirspeedMps() const;
    double GetHeightM() const;
    double GetLastBrakeDistanceM() const { return BrakeStop.LastDistanceM; }
    double GetLastBrakeEntryMps() const { return BrakeStop.LastEntryMps; }
    double GetLastCoastDistanceM() const { return CoastStop.LastDistanceM; }
    double GetLastCoastEntryMps() const { return CoastStop.LastEntryMps; }
    FString GetFlightStatus() const;

protected:
    virtual void BeginPlay() override;
    virtual void Landed(const FHitResult& Hit) override;

private:
    struct FPlanarStop
    {
        double DistanceM = 0.0;
        double DurationSeconds = 0.0;
        double EntryMps = 0.0;
        double LastDistanceM = -1.0;
        double LastEntryMps = 0.0;
        bool bInProgress = false;
    };

    struct FNeonVault
    {
        FVector Start = FVector::ZeroVector;
        FVector Raised = FVector::ZeroVector;
        FVector Across = FVector::ZeroVector;
        FVector Landing = FVector::ZeroVector;
        TWeakObjectPtr<UPrimitiveComponent> Floor;
        TWeakObjectPtr<UPrimitiveComponent> Hurdle;
        TWeakObjectPtr<UAnimMontage> Montage;
        int32 FloorItem = INDEX_NONE;
        int32 HurdleItem = INDEX_NONE;
        int32 EntryHealth = 0;
        double Progress = 0.;
        double Seconds = .60;
    };

    struct FNeonLedge
    {
        enum class EPhase : uint8 { Catching, Hanging, Mantling };

        FVector Start = FVector::ZeroVector;
        FVector Hang = FVector::ZeroVector;
        FVector Rise = FVector::ZeroVector;
        FVector Stand = FVector::ZeroVector;
        TWeakObjectPtr<UPrimitiveComponent> Terrace;
        TWeakObjectPtr<UPrimitiveComponent> Face;
        TWeakObjectPtr<UAnimMontage> Montage;
        int32 TerraceItem = INDEX_NONE;
        int32 FaceItem = INDEX_NONE;
        int32 EntryHealth = 0;
        EPhase Phase = EPhase::Catching;
        double Elapsed = 0.;
        bool bMantleRequested = false;
    };

    FVector GetViewAxis(EAxis::Type Axis) const;
    FVector GetNeonMoveIntent() const;
    void StepFlight(double StepSeconds);
    void SweepFlight(const FVector& Displacement, double StepSeconds, bool bBreachCarry = false);
    void StepNeonBattleLaunch(double StepSeconds);
    void StepNeonPursuit(double StepSeconds);
    void StepNeonSidestep(double StepSeconds);
    void FinishNeonSidestep(const TCHAR* Reason);
    void StepNeonFlightPassage(double StepSeconds);
    enum class ENeonLandingRoute : uint8 { Meridian, EastGrid, EastRoof };
    bool TryStartNeonLandingPassage(const FVector& Aim, ENeonLandingRoute Route = ENeonLandingRoute::Meridian);
    void StartNeonPursuitFlight(float Duration, const TCHAR* Event, bool bAssisted);
    bool FindNeonWallFace(const FVector& Toward, FHitResult& Wall, bool bAllowSeams = false) const;
    void ReboundFromNeonWall(const FVector& Outward);
    bool TryBeginNeonWallRun(const FVector& Forward);
    bool RefreshNeonWallRunContact();
    bool ReleaseBrokenNeonWallRun();
    void TickNeonWallRun(float DeltaSeconds);
    void FinishNeonWallRun(bool bRebound);
    bool TryBeginNeonVault(const FVector& Intent);
    void TickNeonVault(float DeltaSeconds);
    void FinishNeonVault(bool bCompleted);
    bool TryCatchNeonLedge(const FVector& Intent);
    void StartNeonMantle();
    bool ReleaseBrokenNeonLedge();
    void TickNeonLedge(float DeltaSeconds);
    void FinishNeonLedge(bool bCompleted);
    bool TryRestoreNeonWalkingOn(const UPrimitiveComponent* Surface, int32 Item);
    static bool IsNeonSupportGone(const UPrimitiveComponent* Surface, int32 Item);
    void BeginNeonSupportRecovery(const FVector& Outward);
    void UpdateNeonXR(float DeltaSeconds);
    void UpdateNeonXRPresentation(bool bFirstPerson);
    void FinishNeonPursuit(bool bReachedRange);
    bool HasWalkableSurfaceBelow() const;
    void SetLandingAssist(bool bEnabled);
    void FinishLanding();
    void ReturnToLaunch(const TCHAR* Reason);
    void BeginPlanarStop(FPlanarStop& Stop, const TCHAR* Event, double EntrySpeed);
    void SamplePlanarStop(FPlanarStop& Stop, const TCHAR* Event, double Deceleration,
        double PreviousSpeed, const FVector& PositionBefore, double StepSeconds);
    void RefreshFlightPose(float DeltaSeconds);
    void RestoreWalkingPose();
    void LogFlightEvent(const TCHAR* Event, double SpeedMps, const FString& Details = FString()) const;

    UPROPERTY() TObjectPtr<UAnimSequence> FlightPose;
    UPROPERTY() TObjectPtr<UAnimSequence> NeonWallReboundPose;
    UPROPERTY() TObjectPtr<UAnimSequence> NeonWallRunPose;
    UPROPERTY() TObjectPtr<UAnimSequence> NeonVaultPose;
    UPROPERTY() TObjectPtr<UAnimSequence> NeonSidestepLeftPose;
    UPROPERTY() TObjectPtr<UAnimSequence> NeonSidestepRightPose;
    UPROPERTY() TObjectPtr<UAnimSequence> NeonLedgeHangPose;
    UPROPERTY() TObjectPtr<UAnimSequence> NeonMantlePose;
    UPROPERTY() TObjectPtr<URiverlightTrackedXR> NeonXR;
    UPROPERTY() TObjectPtr<UHapticFeedbackEffect_Curve> NeonImpactHaptic;

    TWeakObjectPtr<ARiverlightNeonBattleDirector> NeonBattleDirector;
    TWeakObjectPtr<ARiverlightSkyCombat> NeonCombat;
    TOptional<FNeonVault> NeonVault;
    TOptional<FNeonLedge> NeonLedge;
    TWeakObjectPtr<UPrimitiveComponent> NeonWallRunSurface;
    TWeakObjectPtr<UAnimMontage> NeonWallRunMontage;
    FRiverlightTrackedHandStrike NeonHands[2];
    uint64 NeonHandMissTokens[2]{};
    bool bNeonHandWasTracked[2]{};
    FVector FlightVelocity = FVector::ZeroVector;
    FVector GroundMeshLocation = FVector::ZeroVector;
    FQuat GroundMeshRotation = FQuat::Identity;
    FVector GroundCameraOffset = FVector::ZeroVector;
    FVector LandedPosition = FVector::ZeroVector;
    FVector NeonWallRunPoint = FVector::ZeroVector;
    FVector NeonWallRunNormal = FVector::ZeroVector;
    FVector NeonWallRunTangent = FVector::ZeroVector;
    float GroundCameraFov = 72.f;
    float NeonCameraPulse = 0.f;
    float NeonLaunchRemaining = 0.f;
    float NeonPursuitRemaining = 0.f;
    float NeonWallRunRemaining = 0.f;
    int32 NeonWallRunItem = INDEX_NONE;
    float GroundArmLength = 422.f;
    float ForwardInput = 0.f;
    float RightInput = 0.f;
    float FlightTilt = 0.f;
    float FlightBank = 0.f;
    double TakeoffTargetZ = 0.0;
    double SimulationSeconds = 0.0;
    double LastCollisionSeconds = -1.0;
    double NextLandingProbeSeconds = 0.0;
    double NextNeonLedgeProbe = 0.0;
    double NeonRecoveryGripUntil = -1.0;
    FPlanarStop BrakeStop;
    FPlanarStop CoastStop;
    struct FNeonSidestep
    {
        FVector Start;
        FVector Direction;
        double Distance;
        double Duration;
        double Elapsed = 0.0;
        bool bGrounded;
        bool bPlaysPose;
    };
    TOptional<FNeonSidestep> NeonSidestep;
    double NeonSidestepReadyAt = 0.0;
    struct FNeonFlightPassage
    {
        TArray<FVector, TInlineAllocator<5>> Waypoints;
        TWeakObjectPtr<UPrimitiveComponent> Deck;
        TOptional<FVector> QueuedAscentAim;
        int32 DeckItem = INDEX_NONE;
        int32 NextWaypoint = 0;
        bool bAssistedLanding = false;
        ENeonLandingRoute LandingRoute = ENeonLandingRoute::Meridian;
        bool bRedirectedLanding = false;
        bool bRoofGuardHeld = false;
    };
    TOptional<FNeonFlightPassage> NeonFlightPassage;

    bool bInFlight = false;
    bool bSparringCamera = false;
    bool bNeonBattleFlight = false;
    bool bUsedNeonWallRebound = false;
    bool bUsedNeonWallRun = false;
    bool bUsedNeonLedge = false;
    bool bUsedNeonRecoveryGrip = false;
    bool bNeonXRRequested = false;
    bool bNeonXRPresentation = false;
    bool bNeonXRHadFocus = false;
    bool bNeonXRSnapHeld = false;
    bool bNeonXRStickReported = false;
    bool bNeonXRKickHeld = false;
    bool bNeonXRGripHeld = false;
    bool bNeonXRGrabbedWithGrip = false;
    FKey NeonXRChiInputKey;
    bool bNeonXRChiReleasePending = false;
    bool bNeonXRBoost = false;
    float NeonXRVertical = 0.f;
    double NeonXRReadoutAt = 0.;
    bool bReachedNeonPursuitRange = false;
    bool bTakingOff = false;
    bool bLandingAssist = false;
    bool bLandingFloorAvailable = false;
    bool bClimbHeld = false;
    bool bDescentHeld = false;
    bool bBoostHeld = false;
    bool bBrakeHeld = false;
    bool bReportedBoostPeak = false;
    bool bReportedFarSide = false;
    bool bLandedOnFarSide = false;
    bool bWaitingForGroundWalk = false;
};
