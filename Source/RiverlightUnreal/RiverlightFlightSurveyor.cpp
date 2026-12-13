#include "RiverlightFlightSurveyor.h"
#include "RiverlightFlightDynamics.h"
#include "RiverlightCourtyardCombo.h"
#include "RiverlightNeonBattleCity.h"
#include "RiverlightNeonBattleDirector.h"
#include "RiverlightSkyCombat.h"
#include "RiverlightTrackedXR.h"

#include "Animation/AnimSequence.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpringArmComponent.h"
#include "Haptics/HapticFeedbackEffect_Curve.h"
#include "InputCoreTypes.h"
#include "Misc/App.h"
#include "UObject/ConstructorHelpers.h"

DEFINE_LOG_CATEGORY_STATIC(LogRiverlightFlight, Log, All);

namespace
{
    const FVector LaunchPosition(-3200, 0, 100);
    constexpr double FarShoreX = 2200.0;
    constexpr double SeaLevelZ = -160.0;
    constexpr double TakeoffLiftCm = 400.0;
    constexpr double MaxFlightHeightCm = 3000.0;
    constexpr double CruiseSpeed = 1150.0;
    constexpr double BoostSpeed = 2600.0;
    constexpr double ThrustAcceleration = 2600.0;
    constexpr double CoastDeceleration = 3200.0;
    constexpr double BrakeDeceleration = ARiverlightFlightSurveyor::BrakeDecelerationMps2 * 100.0;
    constexpr double ClimbSpeed = 600.0;
    constexpr double DescentSpeed = 420.0;
    constexpr double LandingDescentSpeed = 250.0;
    constexpr double LandingHorizontalSpeed = 200.0;
    constexpr double VerticalAcceleration = 1800.0;
    constexpr double FlightStepSeconds = 1.0 / 120.0;
    constexpr float NeonWallRunDuration = 1.05f;

}

ARiverlightFlightSurveyor::ARiverlightFlightSurveyor()
{
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.TickGroup = TG_PostPhysics;
    NeonXR = CreateDefaultSubobject<URiverlightTrackedXR>(TEXT("NeonOpenXRRig"));

    static ConstructorHelpers::FObjectFinder<UAnimSequence> HoverPose(
        TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Jump/MM_Fall_Loop.MM_Fall_Loop"));
    FlightPose = HoverPose.Object;
}

void ARiverlightFlightSurveyor::BeginPlay()
{
    Super::BeginPlay();
    GroundMeshLocation = GetMesh()->GetRelativeLocation();
    GroundMeshRotation = GetMesh()->GetRelativeRotation().Quaternion();
    GroundCameraOffset = Boom->SocketOffset;
    GroundCameraFov = Camera->FieldOfView;
    GroundArmLength = Boom->TargetArmLength;
    if (bNeonBattleFlight)
    {
        ReturnToLaunch(TEXT("neon_siege"));
    }
}

FVector ARiverlightFlightSurveyor::GetViewAxis(EAxis::Type Axis) const
{
    const double Yaw = IsNeonXRActive() ? GetNeonCombatAim().Rotation().Yaw
        : GetController() ? GetController()->GetControlRotation().Yaw : GetActorRotation().Yaw;
    return FRotationMatrix(FRotator(0, Yaw, 0)).GetUnitAxis(Axis);
}

FVector ARiverlightFlightSurveyor::GetNeonMoveIntent() const
{
    return GetViewAxis(EAxis::X) * ForwardInput + GetViewAxis(EAxis::Y) * RightInput;
}

void ARiverlightFlightSurveyor::EnableNeonXR(ARiverlightSkyCombat& Combat)
{
    if (IsLocallyControlled() && NeonXR && !bNeonXRRequested)
    {
        NeonCombat = &Combat;
        bNeonXRRequested = true;
        if (NeonXR->Initialize(true))
        {
            AddTickPrerequisiteComponent(NeonXR);
            NeonImpactHaptic = NewObject<UHapticFeedbackEffect_Curve>(this);
            NeonImpactHaptic->HapticDetails.Amplitude.GetRichCurve()->AddKey(0.f, .66f);
            NeonImpactHaptic->HapticDetails.Amplitude.GetRichCurve()->AddKey(.078f, 0.f);
            NeonImpactHaptic->HapticDetails.Frequency.GetRichCurve()->AddKey(0.f, .58f);
            NeonImpactHaptic->HapticDetails.Frequency.GetRichCurve()->AddKey(.078f, .26f);
        }
    }
}

bool ARiverlightFlightSurveyor::IsNeonXRActive() const
{
    return bNeonXRRequested && NeonXR && NeonXR->IsActive();
}

void ARiverlightFlightSurveyor::PressNeonXRPrimary(FKey Key)
{
    const auto* PC = Cast<APlayerController>(GetController());
    auto* Combat = NeonCombat.Get();
    if (!PC || !Combat || !IsNeonXRActive() || (FApp::UseVRFocus() && !FApp::HasVRFocus())
        || NeonXRChiInputKey.IsValid())
    {
        return;
    }
    const float OffGrip = FMath::Max(PC->GetInputAnalogKeyState(EKeys::OculusTouch_Left_Grip_Axis),
        PC->GetInputAnalogKeyState(EKeys::ValveIndex_Left_Grip_Axis));
    if (OffGrip <= .65f)
    {
        ToggleFlight();
        return;
    }
    FTransform RightHand, LeftHand;
    if (NeonXR->TryGetHandTransform(false, LeftHand) && NeonXR->TryGetHandTransform(true, RightHand)
        && Combat->BeginNeonChi(&RightHand))
    {
        NeonXRChiInputKey = Key;
    }
}

void ARiverlightFlightSurveyor::ReleaseNeonXRPrimary(FKey Key)
{
    if (NeonXRChiInputKey.IsValid() && Key == NeonXRChiInputKey)
    {
        // The post-physics XR tick samples the current tracked pose after the grip components update.
        bNeonXRChiReleasePending = true;
    }
}

int32 ARiverlightFlightSurveyor::GetNeonXRChiPercent() const
{
    const auto* Combat = NeonCombat.Get();
    return NeonXRChiInputKey.IsValid() && Combat && Combat->IsNeonChiCharging()
        ? FMath::RoundToInt(FMath::Clamp(Combat->GetNeonChiCharge(), 0.f, 1.f) * 100.f) : INDEX_NONE;
}

FVector ARiverlightFlightSurveyor::GetNeonCombatAim() const
{
    FTransform Head;
    if (IsNeonXRActive() && NeonXR->TryGetCombatHead(Head))
    {
        return Head.GetUnitAxis(EAxis::X);
    }
    return GetControlRotation().Vector();
}

int32 ARiverlightFlightSurveyor::GetNeonHostileImpactPercent() const
{
    const auto* Director = NeonBattleDirector.Get();
    return Director ? Director->GetLastHostileImpactPercent() : INDEX_NONE;
}

FString ARiverlightFlightSurveyor::GetNeonXRStatus() const
{
    return bNeonXRRequested && NeonXR ? NeonXR->GetStatus() : FString();
}

void ARiverlightFlightSurveyor::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
    if (!bNeonXRRequested || !NeonXR || !NeonXR->TryGetCameraView(DeltaTime, OutResult))
    {
        Super::CalcCamera(DeltaTime, OutResult);
    }
}

void ARiverlightFlightSurveyor::UpdateNeonXRPresentation(bool bFirstPerson)
{
    if (bNeonXRPresentation == bFirstPerson)
    {
        return;
    }
    bNeonXRPresentation = bFirstPerson;
    GetCharacterMovement()->MaxWalkSpeed = bFirstPerson ? 470.f : 950.f;
    GetCharacterMovement()->MaxAcceleration = bFirstPerson ? 2300.f : 4200.f;
    GetMesh()->SetOwnerNoSee(bFirstPerson);
    TArray<USceneComponent*> Armor;
    GetMesh()->GetChildrenComponents(true, Armor);
    for (auto* Child : Armor)
    {
        if (auto* Piece = Cast<UPrimitiveComponent>(Child))
        {
            Piece->SetOwnerNoSee(bFirstPerson);
        }
    }
}

void ARiverlightFlightSurveyor::UpdateNeonXR(float DeltaSeconds)
{
    if (!bNeonXRRequested || !NeonXR)
    {
        return;
    }
    auto* PC = Cast<APlayerController>(GetController());
    auto* Combat = NeonCombat.Get();
    auto* Director = NeonBattleDirector.Get();
    const bool bTracked = IsNeonXRActive();
    UpdateNeonXRPresentation(bTracked || NeonXR->ShouldHoldStandingInput());
    const double Now = GetWorld()->GetTimeSeconds();
    if (bTracked && Director && Now >= NeonXRReadoutAt)
    {
        NeonXRReadoutAt = Now + .095;
        NeonXR->UpdateCombatReadout(Director->GetPilotHealth(), Director->GetEnemyCount(),
            Director->HasGrabbedHostile(), Director->GetRailCharge(), Director->GetLastHostileImpactPercent(),
            Director->IsDojoTraining() ? Director->GetDojoCue() : Combat ? Combat->GetNeonGroundCombatCue() : nullptr);
    }
    if (!bTracked || !PC || !Combat || !Director || (FApp::UseVRFocus() && !FApp::HasVRFocus()))
    {
        if (bNeonXRHadFocus || NeonXRChiInputKey.IsValid())
        {
            bNeonXRHadFocus = bNeonXRGrabbedWithGrip = false;
            ClearFlightInput();
            if (Director) { Director->CancelGrab(); }
            if (Combat) { Combat->SetGuard(false); }
        }
        return;
    }

    const auto ReadAxis = [PC](const FKey& Key, const FKey& Alternative)
    {
        const float First = PC->GetInputAnalogKeyState(Key);
        const float Second = PC->GetInputAnalogKeyState(Alternative);
        return FMath::Abs(First) >= FMath::Abs(Second) ? First : Second;
    };
    const auto Thumb = [](float In)
    {
        return FMath::Abs(In) < .19f ? 0.f : FMath::Sign(In) * ((FMath::Abs(In) - .19f) / .81f);
    };
    const float MoveX = Thumb(ReadAxis(EKeys::OculusTouch_Left_Thumbstick_X, EKeys::ValveIndex_Left_Thumbstick_X));
    const float MoveY = Thumb(ReadAxis(EKeys::OculusTouch_Left_Thumbstick_Y, EKeys::ValveIndex_Left_Thumbstick_Y));
    const float Turn = ReadAxis(EKeys::OculusTouch_Right_Thumbstick_X, EKeys::ValveIndex_Right_Thumbstick_X);
    const float Kick = ReadAxis(EKeys::OculusTouch_Right_Trigger_Axis, EKeys::ValveIndex_Right_Trigger_Axis);
    const float Grip = ReadAxis(EKeys::OculusTouch_Right_Grip_Axis, EKeys::ValveIndex_Right_Grip_Axis);
    const float OffGrip = ReadAxis(EKeys::OculusTouch_Left_Grip_Axis, EKeys::ValveIndex_Left_Grip_Axis);
    NeonXRVertical = Thumb(ReadAxis(EKeys::OculusTouch_Right_Thumbstick_Y, EKeys::ValveIndex_Right_Thumbstick_Y));
    bNeonXRBoost = ReadAxis(EKeys::OculusTouch_Left_Trigger_Axis, EKeys::ValveIndex_Left_Trigger_Axis) > .6f;
    if (bLandingAssist && NeonXRVertical > .2f)
    {
        SetLandingAssist(false);
    }

    if (!bNeonXRHadFocus)
    {
        bNeonXRHadFocus = true;
        bNeonXRGripHeld = Grip > .36f;
        bNeonXRKickHeld = Kick > .36f;
        bNeonXRSnapHeld = FMath::Abs(Turn) > .38f;
        NeonHands[0].Reset();
        NeonHands[1].Reset();
    }
    const auto ReportStickOnce = [this](const TCHAR* Action)
    {
        if (!bNeonXRStickReported)
        {
            bNeonXRStickReported = true;
            UE_LOG(LogRiverlightFlight, Display, TEXT("[RiverlightTrackedXR] event=stick_input action=%s"), Action);
        }
    };
    if (!bNeonXRSnapHeld && FMath::Abs(Turn) >= .68f)
    {
        NeonXR->SnapCombatTurn(FMath::Sign(Turn) * 30.0);
        bNeonXRSnapHeld = true;
        ReportStickOnce(TEXT("snap"));
    }
    else if (FMath::Abs(Turn) <= .38f)
    {
        bNeonXRSnapHeld = false;
    }
    FTransform Frame, Head, HandGrips[2];
    if (!NeonXR->TryGetCombatHead(Head) || !NeonXR->TryGetTrackingOriginTransform(Frame))
    {
        Combat->CancelTrackedGroundChain();
        Combat->ClearTrackedNeonWeapon();
        Combat->CancelNeonChi();
        bNeonXRKickHeld = Kick > .36f;
        bNeonXRGripHeld = Grip > .36f;
        if (bNeonXRGrabbedWithGrip)
        {
            Director->CancelGrab();
            bNeonXRGrabbedWithGrip = false;
        }
        FlightAxisRight(0.f);
        FlightAxisForward(0.f);
        for (int32 Index = 0; Index < 2; ++Index)
        {
            NeonHands[Index].Reset();
            NeonHandMissTokens[Index] = 0;
        }
        return;
    }
    const bool Tracked[2] = {NeonXR->TryGetHandTransform(false, HandGrips[0]), NeonXR->TryGetHandTransform(true, HandGrips[1])};
    if ((bNeonHandWasTracked[0] && !Tracked[0]) || (bNeonHandWasTracked[1] && !Tracked[1]))
    {
        Combat->CancelTrackedGroundChain();
        bNeonXRKickHeld = Kick > .36f;
        for (int32 Index = 0; Index < 2; ++Index)
        {
            NeonHands[Index].Reset();
            NeonHandMissTokens[Index] = 0;
        }
    }
    bNeonHandWasTracked[0] = Tracked[0];
    bNeonHandWasTracked[1] = Tracked[1];
    FlightAxisRight(MoveX);
    FlightAxisForward(MoveY);
    if (!bNeonXRStickReported && (FMath::Abs(MoveX) > .15f || FMath::Abs(MoveY) > .15f))
    {
        ReportStickOnce(TEXT("move"));
    }
    if (PC->WasInputKeyJustPressed(EKeys::OculusTouch_Left_Thumbstick_Click)
        || PC->WasInputKeyJustPressed(EKeys::ValveIndex_Left_Thumbstick_Click))
    {
        RequestNeonJump();
    }
    if (PC->WasInputKeyJustPressed(EKeys::OculusTouch_Left_Y_Click)
        || PC->WasInputKeyJustPressed(EKeys::ValveIndex_Left_B_Click))
    {
        if (OffGrip > .65f) { Combat->ChangeNeonWeapon(); }
        else { Combat->TryNeonPursuit(); }
    }
    if (!bNeonXRKickHeld && Kick >= .72f)
    {
        bNeonXRKickHeld = true;
        if (OffGrip > .65f)
        {
            Combat->TryNeonTap(ERelayTap::HK);
        }
        else if (bNeonXRBoost && !bInFlight && !IsNeonWallRunning())
        {
            Combat->TryNeonTap(ERelayTap::LK);
        }
        else
        {
            Combat->TryNeonDriveKick();
        }
    }
    else if (Kick <= .36f)
    {
        bNeonXRKickHeld = false;
    }

    const FTransform& RightGrip = HandGrips[1];
    const bool bTrackedRight = Tracked[1];
    const bool bRightHandReservedForChi = NeonXRChiInputKey.IsValid();
    if (bRightHandReservedForChi)
    {
        if (!bTrackedRight && Combat->IsNeonChiCharging())
        {
            Combat->CancelNeonChi();
        }
        else if (bTrackedRight && Combat->IsNeonChiCharging())
        {
            Combat->UpdateNeonChiHand(RightGrip);
            if (bNeonXRChiReleasePending)
            {
                Combat->ReleaseNeonChi(&RightGrip);
            }
        }
        if (bNeonXRChiReleasePending)
        {
            NeonXRChiInputKey = FKey();
            bNeonXRChiReleasePending = false;
        }
    }
    if (bTrackedRight && bNeonXRGrabbedWithGrip)
    {
        Director->UpdateTrackedGrabGrip(RightGrip.GetLocation());
    }
    if (!bTrackedRight && bNeonXRGrabbedWithGrip)
    {
        bNeonXRGrabbedWithGrip = false;
        Director->CancelGrab();
    }
    if (!bNeonXRGripHeld && Grip >= .68f)
    {
        bNeonXRGripHeld = true;
        if (!bRightHandReservedForChi && bTrackedRight && !Director->HasGrabbedHostile())
        {
            const FVector Contact = RightGrip.GetLocation();
            Combat->TryNeonGrab(&Contact);
            bNeonXRGrabbedWithGrip = Director->HasGrabbedHostile();
        }
    }
    else if (bNeonXRGripHeld && Grip <= .32f)
    {
        bNeonXRGripHeld = false;
        if (bNeonXRGrabbedWithGrip && bTrackedRight && Director->HasGrabbedHostile())
        {
            Combat->TryNeonGrab();
        }
        bNeonXRGrabbedWithGrip = false;
    }

    if (Combat->HasNeonWeapon())
    {
        const bool bSupport = OffGrip > .65f && Tracked[0];
        if (Combat->UpdateTrackedNeonWeapon(bTrackedRight && !bRightHandReservedForChi ? &RightGrip : nullptr,
            bSupport ? &HandGrips[0] : nullptr, DeltaSeconds))
        {
            PC->PlayHapticEffect(NeonImpactHaptic, EControllerHand::Right);
        }
    }

    if (Director->GetPilotHealth() <= 0 || IsNeonBattleLaunched() || IsNeonPursuing() || IsNeonVaulting() || IsNeonLedgeTraversing()
        || Combat->IsGuardHeld() || Director->HasGrabbedHostile())
    {
        NeonHands[0].Reset();
        NeonHands[1].Reset();
        NeonHandMissTokens[0] = NeonHandMissTokens[1] = 0;
        return;
    }

    const FVector Facing = Head.GetUnitAxis(EAxis::X);
    const FVector ForwardLocal = Frame.InverseTransformVectorNoScale(Facing);
    for (int32 Index = 0; Index < 2; ++Index)
    {
        const bool bRight = Index == 1;
        auto& Strike = NeonHands[Index];
        auto& MissToken = NeonHandMissTokens[Index];
        if ((bRight && (bRightHandReservedForChi || Combat->HasNeonWeapon()))
            || (!bRight && OffGrip > .65f && Combat->HasNeonWeapon())
            || !Tracked[Index])
        {
            Strike.Reset();
            MissToken = 0;
            continue;
        }
        if (MissToken && MissToken != Combat->GetTrackedGroundChainToken())
        {
            Strike.Consume();
            MissToken = 0;
        }
        const FVector Shoulder = Head.GetLocation() - FVector(0, 0, 29) + Head.GetUnitAxis(EAxis::Y) * (bRight ? 16. : -16.);
        const FVector ShoulderLocal = Frame.InverseTransformPositionNoScale(Shoulder);
        FVector From, To;
        double Speed = 0.;
        if (Strike.Sample(HandGrips[Index], Frame, DeltaSeconds, From, To, Speed, ForwardLocal, &ShoulderLocal))
        {
            using EResult = ARiverlightNeonBattleDirector::ETrackedStrikeResult;
            const EResult Result = Director->TryTrackedStrike(From, To, Facing, Speed, *Combat);
            if (Result == EResult::Impact || Result == EResult::Spent)
            {
                Strike.Consume();
                MissToken = 0;
                if (Result == EResult::Impact)
                {
                    PC->PlayHapticEffect(NeonImpactHaptic, bRight ? EControllerHand::Right : EControllerHand::Left);
                }
            }
            else if (Result == EResult::SeekingContact && MissToken == 0)
            {
                MissToken = Combat->GetTrackedGroundChainToken();
            }
        }
        if (!Strike.IsExtending() && MissToken)
        {
            Combat->CancelTrackedGroundChain(MissToken);
            MissToken = 0;
        }
    }
}

void ARiverlightFlightSurveyor::FlightAxisForward(float Value)
{
    ForwardInput = FMath::Clamp(Value, -1.f, 1.f);
    if (!bInFlight && !IsNeonWallRunning() && !IsNeonVaulting() && !IsNeonLedgeTraversing() && !IsNeonSidestepping())
    {
        AddMovementInput(GetViewAxis(EAxis::X), ForwardInput);
    }
}

void ARiverlightFlightSurveyor::FlightAxisRight(float Value)
{
    RightInput = FMath::Clamp(Value, -1.f, 1.f);
    if (!bInFlight && !IsNeonWallRunning() && !IsNeonVaulting() && !IsNeonLedgeTraversing() && !IsNeonSidestepping())
    {
        AddMovementInput(GetViewAxis(EAxis::Y), RightInput);
    }
}

void ARiverlightFlightSurveyor::SetClimbHeld(bool bHeld)
{
    bClimbHeld = bHeld;
    if (bHeld && bInFlight && bLandingAssist)
    {
        SetLandingAssist(false);
    }
}

void ARiverlightFlightSurveyor::SetDescentHeld(bool bHeld)
{
    bDescentHeld = bHeld;
}

void ARiverlightFlightSurveyor::SetBoostHeld(bool bHeld)
{
    bBoostHeld = bHeld;
}

void ARiverlightFlightSurveyor::SetBrakeHeld(bool bHeld)
{
    bBrakeHeld = bHeld;
    if (bHeld)
    {
        if (auto* Director = NeonBattleDirector.Get())
        {
            Director->CancelJuggle();
            Director->CancelNeonWallRunKick();
        }
        if (IsNeonLedgeTraversing())
        {
            FinishNeonLedge(false);
        }
        CancelNeonPursuit();
        FinishNeonSidestep(TEXT("brake"));
    }
}

void ARiverlightFlightSurveyor::ClearFlightInput()
{
    if (auto* Director = NeonBattleDirector.Get())
    {
        Director->CancelJuggle();
        Director->CancelNeonWallRunKick();
    }
    if (auto* Combat = NeonCombat.Get())
    {
        if (bNeonXRRequested)
        {
            Combat->CancelTrackedGroundChain();
        }
        Combat->CancelNeonChi();
        Combat->CancelNeonWeaponAction(TEXT("flight_input_cleared"));
        Combat->ClearTrackedNeonWeapon();
    }
    NeonXRChiInputKey = FKey();
    bNeonXRChiReleasePending = false;
    FinishNeonSidestep(TEXT("input_reset"));
    CancelNeonTraversal();
    FinishNeonWallRun(false);
    CancelNeonPursuit();
    ForwardInput = RightInput = 0.f;
    bClimbHeld = bDescentHeld = bBoostHeld = bBrakeHeld = false;
    bNeonXRBoost = false;
    NeonXRVertical = 0.f;
    NeonHands[0].Reset();
    NeonHands[1].Reset();
    NeonHandMissTokens[0] = NeonHandMissTokens[1] = 0;
    bNeonHandWasTracked[0] = bNeonHandWasTracked[1] = false;
    ConsumeMovementInputVector();
}

bool ARiverlightFlightSurveyor::CanTravel() const
{
    return !bInFlight && GetCharacterMovement()->IsMovingOnGround();
}

void ARiverlightFlightSurveyor::AcceptVehicleLanding(bool bReachedFarShore)
{
    bLandedOnFarSide |= bReachedFarShore;
    LandedPosition = GetActorLocation();
    bWaitingForGroundWalk = true;
    LogFlightEvent(TEXT("vehicle_arrival"), 0.0, bReachedFarShore ? TEXT("side=far") : TEXT("side=near"));
}

double ARiverlightFlightSurveyor::GetAirspeedMps() const
{
    return FlightVelocity.Size2D() * 0.01;
}

double ARiverlightFlightSurveyor::GetHeightM() const
{
    return (GetActorLocation().Z - GetCapsuleComponent()->GetScaledCapsuleHalfHeight()) * 0.01;
}

FString ARiverlightFlightSurveyor::GetFlightStatus() const
{
    if (!bInFlight)
    {
        return bLandedOnFarSide ? TEXT("Far landing verified") : TEXT("On the ground");
    }
    if (bTakingOff)
    {
        return TEXT("Lifting to hover");
    }
    if (bLandingAssist)
    {
        return bLandingFloorAvailable ? TEXT("Landing assist") : TEXT("No deck below. G or Space resumes flight.");
    }
    if (bBrakeHeld)
    {
        return TEXT("Air brake");
    }
    if (bBoostHeld && GetAirspeedMps() >= CruiseSpeed * 0.01)
    {
        return TEXT("Boost");
    }
    return FlightVelocity.IsNearlyZero(8.0) ? TEXT("Hovering") : TEXT("Flying");
}

void ARiverlightFlightSurveyor::UseNeonBattleFlight(ARiverlightNeonBattleDirector& Director, ARiverlightSkyCombat& Combat)
{
    NeonBattleDirector = &Director;
    NeonCombat = &Combat;
    NeonWallReboundPose = LoadObject<UAnimSequence>(nullptr,
        TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_NeonWallRebound.MM_NeonWallRebound"));
    NeonWallRunPose = LoadObject<UAnimSequence>(nullptr,
        TEXT("/Game/Riverlight/Kinetic/Animation/AS_KineticWallRun.AS_KineticWallRun"));
    NeonVaultPose = LoadObject<UAnimSequence>(nullptr,
        TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_RelayLowVault.MM_RelayLowVault"));
    NeonLedgeHangPose = LoadObject<UAnimSequence>(nullptr,
        TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_NeonLedgeHang.MM_NeonLedgeHang"));
    NeonMantlePose = LoadObject<UAnimSequence>(nullptr,
        TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_NeonMantle.MM_NeonMantle"));
    bNeonBattleFlight = true;
    bSparringCamera = true;
    GetCharacterMovement()->MaxWalkSpeed = 950.f;
    GetCharacterMovement()->MaxAcceleration = 4200.f;
    if (HasActorBegunPlay())
    {
        ReturnToLaunch(TEXT("neon_siege"));
    }
}

void ARiverlightFlightSurveyor::PulseNeonBattleCamera(float Amount)
{
    NeonCameraPulse = Amount;
}

bool ARiverlightFlightSurveyor::CanUseNeonBoostKick(const FVector& Aim) const
{
    const double MinimumSpeed = IsNeonXRActive() ? 1650.0 : 3650.0;
    return bNeonBattleFlight && bInFlight && !bTakingOff && !bLandingAssist && !bBrakeHeld
        && !IsNeonBattleLaunched() && !IsNeonPursuing() && (bBoostHeld || bNeonXRBoost)
        && (FMath::Abs(ForwardInput) + FMath::Abs(RightInput)) > .15f
        && FlightVelocity.SizeSquared2D() >= FMath::Square(MinimumSpeed)
        && FVector::DotProduct(FlightVelocity.GetSafeNormal2D(), Aim.GetSafeNormal2D()) >= .72;
}

void ARiverlightFlightSurveyor::RequestNeonJump()
{
    const auto* Director = NeonBattleDirector.Get();
    auto* Movement = GetCharacterMovement();
    if (!Director || bInFlight || IsNeonBattleLaunched() || IsNeonVaulting() || Director->GetPilotHealth() <= 0)
    {
        return;
    }
    if (IsNeonWallRunning())
    {
        if (!ReleaseBrokenNeonWallRun())
        {
            FinishNeonWallRun(Director->CanReboundFromWall() && RefreshNeonWallRunContact());
        }
        return;
    }
    if (IsNeonLedgeTraversing())
    {
        StartNeonMantle();
        return;
    }
    const FVector Intent = GetNeonMoveIntent();
    if (Movement->IsMovingOnGround())
    {
        if (!TryBeginNeonVault(Intent))
        {
            Jump();
        }
        return;
    }
    if (!Movement->IsFalling() || !Director->CanReboundFromWall())
    {
        return;
    }

    const FVector Toward = Intent.GetSafeNormal2D();
    if (Toward.IsNearlyZero() || TryCatchNeonLedge(Intent))
    {
        return;
    }
    if ((bBoostHeld || bNeonXRBoost) && TryBeginNeonWallRun(Toward))
    {
        return;
    }
    FHitResult Wall;
    if (!bUsedNeonWallRebound && NeonWallReboundPose && FindNeonWallFace(Toward, Wall))
    {
        ReboundFromNeonWall(Wall.ImpactNormal.GetSafeNormal2D());
    }
}

bool ARiverlightFlightSurveyor::FindNeonWallFace(const FVector& Toward, FHitResult& Wall, bool bAllowSeams) const
{
    const auto* Capsule = GetCapsuleComponent();
    const ECollisionChannel Channel = Capsule->GetCollisionObjectType();
    FCollisionQueryParams Query(SCENE_QUERY_STAT(NeonWallFace), false, this);
    FCollisionResponseParams Responses;
    Capsule->InitSweepCollisionParams(Query, Responses);
    const FVector Start = GetActorLocation();
    const FVector Reach = Toward * (Capsule->GetScaledCapsuleRadius() + 56.0);
    if (!GetWorld()->LineTraceSingleByChannel(Wall, Start, Start + Reach, Channel, Query, Responses)
        || Wall.bStartPenetrating || FMath::Abs(Wall.ImpactNormal.Z) > .15)
    {
        return false;
    }
    const auto* City = Cast<ARiverlightNeonBattleCity>(Wall.GetActor());
    if (!City || !City->IsTraversableCityWall(Wall))
    {
        return false;
    }
    const FVector Outward = Wall.ImpactNormal.GetSafeNormal2D();
    if (FVector::DotProduct(Toward, Outward) > -.55)
    {
        return false;
    }

    const FVector Side = FVector::CrossProduct(Outward, FVector::UpVector) * 27.0;
    const FVector Height(0, 0, 31.0);
    for (const FVector& Offset : {Side, -Side, Height, -Height})
    {
        FHitResult Edge;
        if (!GetWorld()->LineTraceSingleByChannel(Edge, Start + Offset, Start + Offset + Reach, Channel, Query, Responses)
            || Edge.bStartPenetrating || FVector::DotProduct(Edge.ImpactNormal, Wall.ImpactNormal) < .97)
        {
            return false;
        }
        const bool bSame = Edge.GetComponent() == Wall.GetComponent() && Edge.Item == Wall.Item;
        if (!bSame && (!bAllowSeams || Edge.GetActor() != City || !City->IsTraversableCityWall(Edge)
            || FMath::Abs(FVector::DotProduct(Edge.ImpactPoint - Wall.ImpactPoint, Outward)) > 9.0))
        {
            return false;
        }
    }
    return true;
}

void ARiverlightFlightSurveyor::ReboundFromNeonWall(const FVector& Outward)
{
    if (bUsedNeonWallRebound || !NeonWallReboundPose)
    {
        return;
    }
    const auto* Capsule = GetCapsuleComponent();
    const ECollisionChannel Channel = Capsule->GetCollisionObjectType();
    FCollisionQueryParams Query(SCENE_QUERY_STAT(NeonWallRebound), false, this);
    FCollisionResponseParams Responses;
    Capsule->InitSweepCollisionParams(Query, Responses);
    const FVector Start = GetActorLocation();
    const bool bVR = IsNeonXRActive();
    const FVector Planar = GetCharacterMovement()->Velocity.GetSafeNormal2D();
    const FVector Tangent = FVector::VectorPlaneProject(Planar, Outward);
    const FVector Launch = (Outward * (bVR ? 780.0 : 1250.0) + Tangent * (bVR ? 160.0 : 340.0))
        + FVector(0, 0, bVR ? 500.0 : 735.0);
    const FCollisionShape Clearance = Capsule->GetCollisionShape(-4.f);
    if (GetWorld()->SweepTestByChannel(Start, Start + Launch * .12, Capsule->GetComponentQuat(),
        Channel, Clearance, Query, Responses))
    {
        return;
    }

    bUsedNeonWallRebound = true;
    StopJumping();
    if (!bVR)
    {
        SetActorRotation(FRotator(0, Launch.Rotation().Yaw, 0));
    }
    LaunchCharacter(Launch, true, true);
    if (auto* Anim = GetMesh()->GetAnimInstance())
    {
        Anim->PlaySlotAnimationAsDynamicMontage(NeonWallReboundPose.Get(), TEXT("DefaultSlot"), .035f, .12f, 1.5f);
    }
    PulseNeonBattleCamera(bVR ? 0.f : 4.f);
    LogFlightEvent(TEXT("wall_rebound"), Launch.Size() * .01);
}

bool ARiverlightFlightSurveyor::TryBeginNeonWallRun(const FVector& Forward)
{
    if (bUsedNeonWallRun || !NeonWallRunPose || NeonWallRunPose->HasRootMotion())
    {
        return false;
    }
    const FVector Side = FVector::CrossProduct(FVector::UpVector, Forward);
    for (const FVector& Probe : {Side, -Side})
    {
        FHitResult Wall;
        if (!FindNeonWallFace(Probe, Wall, true))
        {
            continue;
        }
        const FVector Normal = Wall.ImpactNormal.GetSafeNormal2D();
        const FVector Tangent = FVector::VectorPlaneProject(Forward, Normal).GetSafeNormal();
        if (FVector::DotProduct(Tangent, Forward) < .68)
        {
            continue;
        }
        NeonWallRunSurface = Wall.GetComponent();
        NeonWallRunItem = Wall.Item;
        NeonWallRunPoint = Wall.ImpactPoint;
        NeonWallRunNormal = Normal;
        NeonWallRunTangent = Tangent;
        NeonWallRunRemaining = NeonWallRunDuration;
        bUsedNeonWallRun = true;
        StopJumping();
        ConsumeMovementInputVector();
        GetCharacterMovement()->StopMovementImmediately();
        GetCharacterMovement()->SetMovementMode(MOVE_None);
        if (!IsNeonXRActive())
        {
            SetActorRotation(FRotator(0, Tangent.Rotation().Yaw, 0));
            const double Roll = FVector::DotProduct(Normal, GetActorRightVector()) > 0.0 ? 17.0 : -17.0;
            GetMesh()->SetRelativeRotation(FRotator(0, 0, Roll).Quaternion() * GroundMeshRotation);
        }
        if (auto* Anim = GetMesh()->GetAnimInstance())
        {
            NeonWallRunMontage = Anim->PlaySlotAnimationAsDynamicMontage(
                NeonWallRunPose.Get(), TEXT("DefaultSlot"), .055f, .11f, 1.25f, 4);
        }
        LogFlightEvent(TEXT("neon_wall_run_begin"), IsNeonXRActive() ? 7.6 : 12.4);
        return true;
    }
    return false;
}

bool ARiverlightFlightSurveyor::RefreshNeonWallRunContact()
{
    FHitResult Wall;
    if (!FindNeonWallFace(-NeonWallRunNormal, Wall, true)
        || FVector::DotProduct(Wall.ImpactNormal, NeonWallRunNormal) < .97
        || FMath::Abs(FVector::DotProduct(Wall.ImpactPoint - NeonWallRunPoint, NeonWallRunNormal)) > 9.0)
    {
        return false;
    }
    if (Wall.GetComponent() != NeonWallRunSurface.Get() || Wall.Item != NeonWallRunItem)
    {
        NeonWallRunSurface = Wall.GetComponent();
        NeonWallRunItem = Wall.Item;
        LogFlightEvent(TEXT("neon_wall_run_transfer"), (IsNeonXRActive() ? 760.0 : 1240.0) * .01);
    }
    return true;
}

bool ARiverlightFlightSurveyor::ReleaseBrokenNeonWallRun()
{
    if (!IsNeonWallRunning() || !IsNeonSupportGone(NeonWallRunSurface.Get(), NeonWallRunItem))
    {
        return false;
    }
    FinishNeonWallRun(false);
    BeginNeonSupportRecovery(NeonWallRunNormal);
    return true;
}

bool ARiverlightFlightSurveyor::TryExitNeonWallRunWithKick(const FVector& View, FVector& StrikeAim)
{
    if (!IsNeonWallRunning() || bUsedNeonWallRebound || bBrakeHeld)
    {
        return false;
    }
    if (ReleaseBrokenNeonWallRun())
    {
        return false;
    }
    if (!RefreshNeonWallRunContact())
    {
        FinishNeonWallRun(false);
        return false;
    }
    const FVector PlanarView = View.GetSafeNormal2D();
    if (PlanarView.IsNearlyZero() || FVector::DotProduct(PlanarView, NeonWallRunNormal) < -.18)
    {
        return false;
    }
    const FVector Outgoing = (PlanarView * .82 + NeonWallRunNormal * .72
        + NeonWallRunTangent * .16).GetSafeNormal2D();
    const bool bVR = IsNeonXRActive();
    const FVector Velocity = Outgoing * (bVR ? 890.0 : 1490.0) + FVector(0, 0, bVR ? 195.0 : 295.0);
    const FVector Start = GetActorLocation();
    const auto* Capsule = GetCapsuleComponent();
    FCollisionQueryParams Query(SCENE_QUERY_STAT(NeonWallRunKick), false, this);
    FCollisionResponseParams Responses;
    Capsule->InitSweepCollisionParams(Query, Responses);
    if (GetWorld()->SweepTestByChannel(Start, Start + Velocity * .16, Capsule->GetComponentQuat(),
        Capsule->GetCollisionObjectType(), Capsule->GetCollisionShape(-4.f), Query, Responses))
    {
        return false;
    }

    FinishNeonWallRun(false);
    bUsedNeonWallRebound = true;
    StopJumping();
    ConsumeMovementInputVector();
    GetCharacterMovement()->Velocity = Velocity;
    if (!bVR)
    {
        SetActorRotation(FRotator(0, Outgoing.Rotation().Yaw, 0));
    }
    StrikeAim = (Outgoing + FVector(0, 0, FMath::Clamp(View.Z, -.46, .24))).GetSafeNormal();
    LogFlightEvent(TEXT("neon_wall_run_kick_exit"), Velocity.Size() * .01);
    return true;
}

void ARiverlightFlightSurveyor::TickNeonWallRun(float DeltaSeconds)
{
    if (ReleaseBrokenNeonWallRun())
    {
        return;
    }
    if (!RefreshNeonWallRunContact())
    {
        FinishNeonWallRun(false);
        return;
    }
    const float Seconds = FMath::Min3(DeltaSeconds, .08f, NeonWallRunRemaining);
    const double Progress = 1.0 - NeonWallRunRemaining / NeonWallRunDuration;
    const double Speed = IsNeonXRActive() ? 760.0 : 1240.0;
    const FVector Velocity = NeonWallRunTangent * Speed + FVector(0, 0, FMath::Lerp(275.0, -135.0, Progress));
    FHitResult Obstruction;
    SetActorLocation(GetActorLocation() + Velocity * Seconds, true, &Obstruction, ETeleportType::None);
    if (Obstruction.bBlockingHit || NeonWallRunRemaining <= Seconds)
    {
        FinishNeonWallRun(false);
        return;
    }
    NeonWallRunRemaining -= Seconds;
}

void ARiverlightFlightSurveyor::FinishNeonWallRun(bool bRebound)
{
    if (!IsNeonWallRunning())
    {
        return;
    }
    NeonWallRunRemaining = 0.f;
    NeonWallRunSurface.Reset();
    NeonWallRunItem = INDEX_NONE;
    if (auto* Anim = GetMesh()->GetAnimInstance(); Anim && NeonWallRunMontage.IsValid())
    {
        Anim->Montage_Stop(.10f, NeonWallRunMontage.Get());
    }
    NeonWallRunMontage.Reset();
    GetMesh()->SetRelativeRotation(GroundMeshRotation);
    GetCharacterMovement()->SetMovementMode(MOVE_Falling);
    GetCharacterMovement()->Velocity = NeonWallRunTangent * (IsNeonXRActive() ? 650.0 : 1030.0)
        + FVector(0, 0, -90.0);
    if (bRebound)
    {
        ReboundFromNeonWall(NeonWallRunNormal);
    }
    LogFlightEvent(TEXT("neon_wall_run_end"), GetCharacterMovement()->Velocity.Size() * .01);
}

void ARiverlightFlightSurveyor::Landed(const FHitResult& Hit)
{
    Super::Landed(Hit);
    if (auto* Director = NeonBattleDirector.Get()) { Director->CancelNeonWallRunKick(); }
    bUsedNeonWallRebound = false;
    bUsedNeonWallRun = false;
    bUsedNeonLedge = false;
    bUsedNeonRecoveryGrip = false;
    NeonRecoveryGripUntil = -1.0;
}

void ARiverlightFlightSurveyor::ApplyNeonBattleLaunch(const FVector& WorldVelocity, float Seconds)
{
    if (!bNeonBattleFlight || IsNeonBattleLaunched() || Seconds <= 0.f)
    {
        return;
    }

    FinishNeonSidestep(TEXT("rival_launch"));
    CancelNeonTraversal();
    FinishNeonWallRun(false);
    if (NeonFlightPassage)
    {
        LogFlightEvent(TEXT("neon_passage_interrupted"), GetAirspeedMps(), TEXT("rival_launch"));
    }
    CancelNeonPursuit();
    StopJumping();
    ConsumeMovementInputVector();
    GetCharacterMovement()->StopMovementImmediately();
    GetCharacterMovement()->SetMovementMode(MOVE_None);
    bTakingOff = bLandingAssist = bLandingFloorAvailable = false;
    BrakeStop.bInProgress = CoastStop.bInProgress = false;
    FlightVelocity = WorldVelocity;
    NeonLaunchRemaining = Seconds;
    PulseNeonBattleCamera(12.f);
    if (FlightPose)
    {
        GetMesh()->PlayAnimation(FlightPose, true);
    }
}

bool ARiverlightFlightSurveyor::HasNeonPursuitRoom(const FVector& Start, const FVector& End) const
{
    if (Start.Equals(End, 1.0))
    {
        return true;
    }
    const auto* Capsule = GetCapsuleComponent();
    FCollisionQueryParams Query(SCENE_QUERY_STAT(NeonPursuitCapsule), false, this);
    const FCollisionResponseParams Responses(Capsule->GetCollisionResponseToChannels());
    const FVector Clearance(0, 0, 3);
    return !GetWorld()->SweepTestByChannel(Start + Clearance, End + Clearance, GetActorQuat(),
        Capsule->GetCollisionObjectType(), Capsule->GetCollisionShape(), Query, Responses);
}

const TCHAR* ARiverlightFlightSurveyor::GetNeonTraversalCue() const
{
    if (IsNeonSidestepping())
    {
        return TEXT("Sidestep");
    }
    if (IsNeonPursuing())
    {
        if (NeonFlightPassage)
        {
            if (NeonFlightPassage->QueuedAscentAim)
            {
                return NeonFlightPassage->bAssistedLanding ? TEXT("East Grid approach queued  |  Brake to cancel")
                    : TEXT("Meridian climb queued  |  Brake to cancel");
            }
            if (!NeonFlightPassage->bAssistedLanding)
            {
                const auto* Director = NeonBattleDirector.Get();
                if (Director && Director->IsMeridianAscentApproach(NeonFlightPassage->Waypoints.Last()))
                {
                    return TEXT("Crossing opening  |  Aim at Meridian and tap Q / D-pad Left to queue climb");
                }
            }
            if (NeonFlightPassage->LandingRoute == ENeonLandingRoute::EastRoof)
            {
                return NeonFlightPassage->bRoofGuardHeld
                    ? TEXT("Guard ready on touchdown  |  Brake to cancel")
                    : TEXT("Climbing to the next tower  |  Hold Guard for touchdown");
            }
            if (NeonFlightPassage->LandingRoute == ENeonLandingRoute::EastGrid)
            {
                return TEXT("Flying to East Grid  |  Brake to cancel");
            }
            return NeonFlightPassage->bAssistedLanding ? TEXT("Climbing to Meridian  |  Brake to cancel")
                : TEXT("Crossing opening  |  Brake to cancel");
        }
        return TEXT("Pursuing  |  Tap attack to follow up");
    }
    if (IsInFlight())
    {
        return TEXT("Airborne");
    }
    const auto* Movement = GetCharacterMovement();
    if (Movement->IsMovingOnGround() && Movement->CurrentFloor.IsWalkableFloor())
    {
        const FHitResult& Floor = Movement->CurrentFloor.HitResult;
        if (const auto* City = Cast<ARiverlightNeonBattleCity>(Floor.GetActor()); City && Floor.GetComponent()
            && Floor.GetComponent()->IsQueryCollisionEnabled())
        {
            if (City->IsIntactMeridianDeck(Floor))
            {
                return IsNeonXRActive() ? TEXT("Meridian deck")
                    : TEXT("Meridian deck  |  Aim at East Grid and tap Q / D-pad Left");
            }
            if (!IsNeonXRActive() && City->IsIntactMeridianGridEastExit(Floor))
            {
                FVector RoofFoot;
                if (City->GetMeridianEastRoofApproach(RoofFoot))
                {
                    return TEXT("East Grid exit  |  Aim up at the next tower and tap Q / D-pad Left");
                }
            }
            if (City->IsIntactMeridianEastRoof(Floor))
            {
                return TEXT("East Grid tower roof");
            }
            if (City->IsIntactMeridianGridLanding(Floor))
            {
                return TEXT("East Grid upper landing  |  Aim charged chi at a facade bay");
            }
            if (City->IsIntactExchangeCanopyRoof(Floor))
            {
                return TEXT("Current Exchange roof");
            }
        }
    }
    return Movement->IsFalling() ? TEXT("Falling") : TEXT("Street level");
}

bool ARiverlightFlightSurveyor::HasNeonGroundStepSupport(const FVector& To) const
{
    const auto* Capsule = GetCapsuleComponent();
    FCollisionQueryParams Query(SCENE_QUERY_STAT(NeonGroundStepSupport), false, this);
    FCollisionResponseParams Responses;
    Capsule->InitSweepCollisionParams(Query, Responses);
    FHitResult Floor;
    // Start above a capsule resting at exact contact height.
    return GetWorld()->SweepSingleByChannel(Floor, To + FVector(0.0, 0.0, 16.0),
        To - FVector(0.0, 0.0, 43.0), Capsule->GetComponentQuat(),
        Capsule->GetCollisionObjectType(), Capsule->GetCollisionShape(), Query, Responses)
        && Floor.IsValidBlockingHit() && GetCharacterMovement()->IsWalkable(Floor);
}

bool ARiverlightFlightSurveyor::TryNeonSidestep(int32 Side)
{
    auto* Combat = NeonCombat.Get();
    auto* Movement = GetCharacterMovement();
    if (!bNeonBattleFlight || !Combat || !Combat->CanBeginNeonTraversal()
        || IsNeonBattleLaunched() || IsNeonPursuing() || IsNeonWallRunning() || IsNeonVaulting() || IsNeonLedgeTraversing()
        || bTakingOff || bBrakeHeld || GetWorld()->GetTimeSeconds() < NeonSidestepReadyAt)
    {
        return false;
    }

    const bool bGrounded = Movement->IsMovingOnGround();
    if (!bGrounded && !bInFlight)
    {
        return false;
    }

    const bool bXR = IsNeonXRActive();
    const double Duration = bXR ? .24 : .21;
    const double Distance = bXR ? 142.0 : bGrounded ? 206.0 : 276.0;
    const double DirectionSign = Side < 0 ? -1.0 : 1.0;
    UAnimSequence* StepPose = nullptr;
    if (!bXR && bGrounded)
    {
        auto& Pose = Side < 0 ? NeonSidestepLeftPose : NeonSidestepRightPose;
        if (!Pose)
        {
            Pose = LoadObject<UAnimSequence>(nullptr, Side < 0
                ? TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_AcademyCounterStepLeft.MM_AcademyCounterStepLeft")
                : TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_AcademyCounterStepRight.MM_AcademyCounterStepRight"));
        }
        StepPose = Pose.Get();
    }

    if (StepPose)
    {
        SetActorRotation(FRotator(0.0, GetViewAxis(EAxis::X).Rotation().Yaw, 0.0));
        GetMesh()->PlayAnimation(StepPose, false);
        GetMesh()->SetPlayRate(static_cast<float>(StepPose->GetPlayLength() / Duration));
    }
    NeonSidestep.Emplace(FNeonSidestep{GetActorLocation(), GetViewAxis(EAxis::Y) * DirectionSign,
        Distance, Duration, 0.0, bGrounded, StepPose != nullptr});
    NeonSidestepReadyAt = GetWorld()->GetTimeSeconds() + .52;
    StopJumping();
    ConsumeMovementInputVector();
    Movement->StopMovementImmediately();
    FlightVelocity = FVector::ZeroVector;
    bLandingAssist = bLandingFloorAvailable = false;
    BrakeStop.bInProgress = CoastStop.bInProgress = false;
    LogFlightEvent(TEXT("neon_sidestep_begin"), 0.0,
        FString::Printf(TEXT("side=%d grounded=%d animated=%d"), Side, bGrounded, StepPose != nullptr));
    return true;
}

void ARiverlightFlightSurveyor::StepNeonSidestep(double StepSeconds)
{
    auto& Step = *NeonSidestep;
    auto* Director = NeonBattleDirector.Get();
    auto* Movement = GetCharacterMovement();
    if (!Director || (Step.bGrounded && !Movement->IsMovingOnGround()))
    {
        FinishNeonSidestep(TEXT("support_lost"));
        return;
    }

    const double OldProgress = Step.Elapsed / Step.Duration;
    Step.Elapsed = FMath::Min(Step.Elapsed + StepSeconds, Step.Duration);
    const double NewProgress = Step.Elapsed / Step.Duration;
    const double Distance = Step.Distance * (FMath::Square(1.0 - OldProgress) - FMath::Square(1.0 - NewProgress));
    const FVector From = GetActorLocation();
    const FVector To = From + Step.Direction * Distance;
    if (!Director->CanAdvancePursuit(From, To))
    {
        FinishNeonSidestep(TEXT("route_blocked"));
        return;
    }

    if (Step.bGrounded && !HasNeonGroundStepSupport(To))
    {
        FinishNeonSidestep(TEXT("ledge"));
        return;
    }

    FHitResult Hit;
    SetActorLocation(To, true, &Hit, ETeleportType::None);
    if (Hit.bBlockingHit || NewProgress >= 1.0)
    {
        FinishNeonSidestep(Hit.bBlockingHit ? TEXT("collision") : TEXT("complete"));
    }
}

void ARiverlightFlightSurveyor::FinishNeonSidestep(const TCHAR* Reason)
{
    if (!NeonSidestep)
    {
        return;
    }
    const FNeonSidestep Step = *NeonSidestep;
    NeonSidestep.Reset();
    if (Step.bPlaysPose)
    {
        RestoreWalkingPose();
    }
    LogFlightEvent(TEXT("neon_sidestep_end"), 0.0, FString::Printf(TEXT("reason=%s distance_cm=%.2f"),
        Reason, FVector::Dist2D(Step.Start, GetActorLocation())));
}

bool ARiverlightFlightSurveyor::TryBeginNeonPursuit(ERiverlightNeonWeapon Weapon)
{
    auto* Director = NeonBattleDirector.Get();
    const auto* Movement = GetCharacterMovement();
    if (!Director || IsNeonBattleLaunched() || IsNeonVaulting() || IsNeonLedgeTraversing() || IsNeonSidestepping() || bBrakeHeld
        || (!bInFlight && !IsNeonWallRunning() && !Movement->IsMovingOnGround() && !Movement->IsFalling()))
    {
        return false;
    }

    const FVector Aim = GetNeonCombatAim();
    if (IsNeonPursuing())
    {
        if (!NeonFlightPassage || NeonFlightPassage->LandingRoute != ENeonLandingRoute::Meridian
            || NeonFlightPassage->QueuedAscentAim
            || (!NeonFlightPassage->bAssistedLanding && !Director->IsMeridianAscentApproach(NeonFlightPassage->Waypoints.Last())))
        {
            return false;
        }

        NeonFlightPassage->QueuedAscentAim = Aim;
        LogFlightEvent(NeonFlightPassage->bAssistedLanding ? TEXT("neon_grid_approach_queued")
            : TEXT("neon_meridian_ascent_queued"), GetAirspeedMps());
        return true;
    }

    FVector Entry, Exit;
    if (!IsNeonXRActive() && Director->TryTakeAirDriveOpening(Aim, Entry, Exit))
    {
        auto& Passage = NeonFlightPassage.Emplace();
        Passage.Waypoints.Add(Entry);
        Passage.Waypoints.Add(Exit);
        StartNeonPursuitFlight(2.1f, TEXT("neon_opening_begin"), true);
        return true;
    }

    if (!IsNeonXRActive() && (TryStartNeonLandingPassage(Aim)
        || TryStartNeonLandingPassage(Aim, ENeonLandingRoute::EastGrid)
        || TryStartNeonLandingPassage(Aim, ENeonLandingRoute::EastRoof)))
    {
        return true;
    }

    if (!Director->BeginPursuit(Aim, Weapon))
    {
        return false;
    }

    StartNeonPursuitFlight(Director->IsBreachPursuit() ? .92f : .70f, TEXT("neon_pursuit_begin"), false);
    return true;
}

bool ARiverlightFlightSurveyor::TryStartNeonLandingPassage(const FVector& Aim, ENeonLandingRoute Route)
{
    auto* Director = NeonBattleDirector.Get();
    FNeonFlightPassage Passage;
    FHitResult Landing;
    if (!Director)
    {
        return false;
    }
    const bool bHasRoute = Route == ENeonLandingRoute::EastRoof
        ? Director->TryBeginMeridianRoofApproach(Aim, Passage.Waypoints, Landing)
        : Route == ENeonLandingRoute::EastGrid
            ? Director->TryBeginMeridianGridApproach(Aim, Passage.Waypoints, Landing)
            : Director->TryBeginMeridianAscent(Aim, Passage.Waypoints, Landing);
    if (!bHasRoute)
    {
        return false;
    }

    Passage.bAssistedLanding = true;
    Passage.LandingRoute = Route;
    Passage.Deck = Landing.GetComponent();
    Passage.DeckItem = Landing.Item;
    NeonFlightPassage.Emplace(MoveTemp(Passage));
    const TCHAR* Event = Route == ENeonLandingRoute::EastRoof ? TEXT("neon_grid_roof_approach_begin")
        : Route == ENeonLandingRoute::EastGrid ? TEXT("neon_grid_approach_begin") : TEXT("neon_meridian_ascent_begin");
    StartNeonPursuitFlight(3.4f, Event, true);
    return true;
}

void ARiverlightFlightSurveyor::StartNeonPursuitFlight(float Duration, const TCHAR* Event, bool bAssisted)
{
    auto* Movement = GetCharacterMovement();
    FinishNeonWallRun(false);
    StopJumping();
    ConsumeMovementInputVector();
    Movement->StopMovementImmediately();
    Movement->SetMovementMode(MOVE_None);
    bInFlight = true;
    bTakingOff = bLandingAssist = bLandingFloorAvailable = bWaitingForGroundWalk = false;
    BrakeStop.bInProgress = CoastStop.bInProgress = false;
    NeonPursuitRemaining = Duration;
    bReachedNeonPursuitRange = false;
    PulseNeonBattleCamera(bAssisted ? 4.f : 11.f);
    if (FlightPose)
    {
        GetMesh()->PlayAnimation(FlightPose, true);
    }
    LogFlightEvent(Event, GetAirspeedMps());
}

bool ARiverlightFlightSurveyor::TrySetNeonRoofLandingGuard(bool bHeld)
{
    if (!NeonFlightPassage || NeonFlightPassage->LandingRoute != ENeonLandingRoute::EastRoof)
    {
        return false;
    }
    if (NeonFlightPassage->bRoofGuardHeld != bHeld)
    {
        NeonFlightPassage->bRoofGuardHeld = bHeld;
        LogFlightEvent(TEXT("neon_grid_roof_guard_intent"), GetAirspeedMps(),
            bHeld ? TEXT("held=1") : TEXT("held=0"));
    }
    return true;
}

void ARiverlightFlightSurveyor::CancelNeonPursuit()
{
    if (IsNeonPursuing())
    {
        FinishNeonPursuit(false);
    }
}

void ARiverlightFlightSurveyor::ToggleFlight()
{
    if (IsNeonBattleLaunched() || IsNeonVaulting() || IsNeonLedgeTraversing())
    {
        return;
    }
    if (bInFlight)
    {
        CancelNeonPursuit();
        SetLandingAssist(!bLandingAssist);
        return;
    }
    const bool bFromWall = IsNeonWallRunning();
    if (!bFromWall && !CanTravel())
    {
        return;
    }

    FinishNeonWallRun(false);
    StopJumping();
    UCharacterMovementComponent* Movement = GetCharacterMovement();
    Movement->StopMovementImmediately();
    Movement->SetMovementMode(MOVE_None);
    ConsumeMovementInputVector();

    FlightVelocity = FVector::ZeroVector;
    const double Altitude = bNeonBattleFlight ? 16500.0 : MaxFlightHeightCm;
    TakeoffTargetZ = FMath::Min(GetActorLocation().Z + (bNeonBattleFlight ? 540.0 : TakeoffLiftCm),
        Altitude + GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
    bInFlight = bTakingOff = true;
    bLandingAssist = bLandingFloorAvailable = false;
    bReportedBoostPeak = bReportedFarSide = bWaitingForGroundWalk = false;
    LastCollisionSeconds = SimulationSeconds - 1.0;
    if (FlightPose)
    {
        GetMesh()->PlayAnimation(FlightPose, true);
    }
    LogFlightEvent(TEXT("takeoff"), 0.0);
}

void ARiverlightFlightSurveyor::SetLandingAssist(bool bEnabled)
{
    if (bEnabled)
    {
        if (auto* Director = NeonBattleDirector.Get()) { Director->CancelJuggle(); }
    }
    bLandingAssist = bEnabled;
    bLandingFloorAvailable = bEnabled && HasWalkableSurfaceBelow();
    NextLandingProbeSeconds = SimulationSeconds + 1.0 / 30.0;
    LogFlightEvent(TEXT("landing_intent"), GetAirspeedMps(), bEnabled ? TEXT("enabled=1") : TEXT("enabled=0"));
}

bool ARiverlightFlightSurveyor::HasWalkableSurfaceBelow() const
{
    const UCapsuleComponent* Body = GetCapsuleComponent();
    const double HalfHeight = Body->GetScaledCapsuleHalfHeight();
    const double Radius = Body->GetScaledCapsuleRadius();
    const FVector Start = GetActorLocation();
    const FVector End(Start.X, Start.Y, SeaLevelZ - 12.0 + HalfHeight);
    FCollisionQueryParams Query(SCENE_QUERY_STAT(RiverlightLandingProbe), false, this);
    FHitResult Hit;
    return Start.Z > End.Z
        && GetWorld()->SweepSingleByChannel(Hit, Start, End, FQuat::Identity, Body->GetCollisionObjectType(),
            FCollisionShape::MakeCapsule(Radius * 0.85, HalfHeight - 3.0), Query,
            FCollisionResponseParams(Body->GetCollisionResponseToChannels()))
        && !Hit.bStartPenetrating && GetCharacterMovement()->IsWalkable(Hit);
}

void ARiverlightFlightSurveyor::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    UpdateNeonXR(DeltaSeconds);
    if (IsNeonBattleLaunched())
    {
        double Remaining = FMath::Min(static_cast<double>(DeltaSeconds), 0.25);
        while (Remaining > UE_SMALL_NUMBER && IsNeonBattleLaunched())
        {
            const double Step = FMath::Min(Remaining, FlightStepSeconds);
            StepNeonBattleLaunch(Step);
            Remaining -= Step;
        }
        if (IsNeonBattleLaunched() || bInFlight)
        {
            RefreshFlightPose(DeltaSeconds);
        }
    }
    else if (IsNeonPursuing())
    {
        double Remaining = FMath::Min(static_cast<double>(DeltaSeconds), 0.25);
        while (Remaining > UE_SMALL_NUMBER && IsNeonPursuing())
        {
            const double Step = FMath::Min(Remaining, FlightStepSeconds);
            StepNeonPursuit(Step);
            Remaining -= Step;
        }
        RefreshFlightPose(DeltaSeconds);
    }
    else if (IsNeonSidestepping())
    {
        double Remaining = FMath::Min(static_cast<double>(DeltaSeconds), 0.25);
        while (Remaining > UE_SMALL_NUMBER && IsNeonSidestepping())
        {
            const double Step = FMath::Min(Remaining, FlightStepSeconds);
            StepNeonSidestep(Step);
            Remaining -= Step;
        }
        if (bInFlight)
        {
            RefreshFlightPose(DeltaSeconds);
        }
    }
    else if (IsNeonWallRunning())
    {
        TickNeonWallRun(DeltaSeconds);
    }
    else if (IsNeonVaulting())
    {
        TickNeonVault(DeltaSeconds);
    }
    else if (IsNeonLedgeTraversing())
    {
        TickNeonLedge(DeltaSeconds);
    }
    else if (bInFlight)
    {
        if (bLandingAssist && SimulationSeconds >= NextLandingProbeSeconds)
        {
            bLandingFloorAvailable = HasWalkableSurfaceBelow();
            NextLandingProbeSeconds = SimulationSeconds + 1.0 / 30.0;
        }
        double Remaining = FMath::Min(static_cast<double>(DeltaSeconds), 0.25);
        while (Remaining > UE_SMALL_NUMBER && bInFlight)
        {
            const double Step = FMath::Min(Remaining, FlightStepSeconds);
            StepFlight(Step);
            Remaining -= Step;
        }
        if (bInFlight)
        {
            RefreshFlightPose(DeltaSeconds);
        }
    }

    if (bNeonBattleFlight)
    {
        RefreshNeonGroundSupport();
        const double Now = GetWorld()->GetTimeSeconds();
        if (!bUsedNeonLedge && !bInFlight && !IsNeonBattleLaunched()
            && GetCharacterMovement()->IsFalling() && Now >= NextNeonLedgeProbe)
        {
            NextNeonLedgeProbe = Now + .065;
            TryCatchNeonLedge(GetNeonMoveIntent());
        }
        NeonCameraPulse = FMath::FInterpTo(NeonCameraPulse, 0.f, DeltaSeconds, 10.f);
        if (!bInFlight && !IsNeonBattleLaunched())
        {
            Camera->SetFieldOfView(GroundCameraFov + NeonCameraPulse);
        }
        const FVector Position = GetActorLocation();
        if (FMath::Abs(Position.X) > 18400.0 || FMath::Abs(Position.Y) > 18400.0)
        {
            // A city boundary redirects the pilot without clearing the encounter.
            SetActorLocation(FVector(FMath::Clamp(Position.X, -18300.0, 18300.0),
                FMath::Clamp(Position.Y, -18300.0, 18300.0), Position.Z), true);
            FlightVelocity *= .2;
            CancelNeonPursuit();
            if (IsNeonBattleLaunched())
            {
                NeonLaunchRemaining = FMath::Min(NeonLaunchRemaining, .08f);
            }
            GetCharacterMovement()->StopMovementImmediately();
        }
    }

    if (GetHeightM() <= SeaLevelZ * 0.01)
    {
        ReturnToLaunch(TEXT("water"));
    }
    if (bWaitingForGroundWalk && CanTravel())
    {
        const double DistanceM = FVector::Dist2D(LandedPosition, GetActorLocation()) * 0.01;
        if (DistanceM >= 0.5)
        {
            bWaitingForGroundWalk = false;
            LogFlightEvent(TEXT("walk"), GetVelocity().Size2D() * 0.01,
                FString::Printf(TEXT("distance_m=%.3f"), DistanceM));
        }
    }
}

void ARiverlightFlightSurveyor::StepNeonPursuit(double StepSeconds)
{
    SimulationSeconds += StepSeconds;
    if (NeonFlightPassage)
    {
        StepNeonFlightPassage(StepSeconds);
        return;
    }
    auto* Director = NeonBattleDirector.Get();
    FVector TargetLocation, TargetVelocity;
    if (!Director || !Director->ReadPursuit(TargetLocation, TargetVelocity))
    {
        FinishNeonPursuit(false);
        return;
    }

    const FVector Before = GetActorLocation();
    const double Distance = FVector::Distance(Before, TargetLocation);
    const bool bJuggle = Director->IsJugglePursuit();
    const bool bBreach = Director->IsBreachPursuit();
    const TOptional<FVector> Waypoint = Director->ReadPursuitWaypoint(Before);
    const double CatchDistance = Director->GetPursuitCatchDistance(IsNeonXRActive());
    if (!Waypoint && Distance <= CatchDistance && Director->HasPursuitCatchClearance(TargetLocation)
        && (!bJuggle || (FMath::Abs(Before.Z - TargetLocation.Z) <= 105.0 && Director->HasJuggleFlightClearance())))
    {
        const double CarrySpeed = bBreach && !IsNeonXRActive() ? 9200.0 : bJuggle ? 760.0 : 5850.0;
        FlightVelocity = TargetVelocity.GetClampedToMaxSize(CarrySpeed);
        FinishNeonPursuit(true);
        return;
    }

    const double HalfHeight = GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    const double ClosingSpeed = FMath::Max(0.0, Distance - (CatchDistance - 20.0)) * 16.0 + 1500.0;
    const double Speed = FMath::Clamp(TargetVelocity.Size() + ClosingSpeed, bJuggle ? 2450.0 : 3900.0,
        bBreach ? 17000.0 : bJuggle ? 10000.0 : 14800.0);
    const double LeadTime = FMath::Clamp((Distance - (CatchDistance - 45.0)) / Speed, .025, .17);
    FVector Lead = Waypoint ? *Waypoint : TargetLocation + TargetVelocity * LeadTime;
    Lead.Z = FMath::Clamp(Lead.Z, HalfHeight + 5.0, 16500.0 + HalfHeight);
    const FVector ToLead = Lead - Before;
    FlightVelocity = ToLead.GetSafeNormal() * Speed;
    const FVector Delta = Waypoint ? ToLead.GetClampedToMaxSize(Speed * StepSeconds) : FlightVelocity * StepSeconds;
    const FVector Desired(
        FMath::Clamp(Before.X + Delta.X, -18300.0, 18300.0),
        FMath::Clamp(Before.Y + Delta.Y, -18300.0, 18300.0),
        FMath::Clamp(Before.Z + Delta.Z, HalfHeight + 4.0, 16500.0 + HalfHeight));
    if (!Director->CanAdvancePursuit(Before, Desired))
    {
        FinishNeonPursuit(false);
        return;
    }
    FHitResult Hit;
    SetActorLocation(Desired, true, &Hit, ETeleportType::None);
    if (Hit.bBlockingHit)
    {
        FinishNeonPursuit(false);
        return;
    }

    NeonPursuitRemaining = FMath::Max(0.f, NeonPursuitRemaining - static_cast<float>(StepSeconds));
    if (!IsNeonPursuing())
    {
        FinishNeonPursuit(false);
    }
}

void ARiverlightFlightSurveyor::StepNeonFlightPassage(double StepSeconds)
{
    auto* Director = NeonBattleDirector.Get();
    const FVector Before = GetActorLocation();
    auto& Passage = *NeonFlightPassage;
    const bool bLastLeg = Passage.NextWaypoint == Passage.Waypoints.Num() - 1;
    const bool bLandingLeg = Passage.bAssistedLanding && bLastLeg;
    const FVector Destination = Passage.Waypoints[Passage.NextWaypoint];
    const FVector Offset = Destination - Before;
    const double RouteSpeed = bLandingLeg ? 630.0 : Passage.bAssistedLanding ? 2850.0 : 2300.0;
    FVector Desired = Before + Offset.GetClampedToMaxSize(RouteSpeed * StepSeconds);
    const auto* Deck = Passage.Deck.Get();
    if (!Director || IsNeonXRActive() || !Director->CanAdvancePursuit(Before, Desired))
    {
        FinishNeonPursuit(false);
        return;
    }

    const auto IsDeckContact = [&](const FHitResult& Contact)
    {
        return Contact.IsValidBlockingHit() && Contact.GetComponent() == Deck
            && Contact.Item == Passage.DeckItem && GetCharacterMovement()->IsWalkable(Contact);
    };
    if (Passage.LandingRoute == ENeonLandingRoute::EastRoof)
    {
        const auto* City = Deck ? Cast<ARiverlightNeonBattleCity>(Deck->GetOwner()) : nullptr;
        if (!City || !City->IsTraversalSurfaceIntact(Deck, Passage.DeckItem))
        {
            LogFlightEvent(TEXT("neon_grid_roof_landing_released"), GetAirspeedMps());
            FinishNeonPursuit(false);
            return;
        }
    }
    bool bAtProbedContact = false;
    if (bLandingLeg)
    {
        const auto* Capsule = GetCapsuleComponent();
        const auto* City = Deck ? Cast<ARiverlightNeonBattleCity>(Deck->GetOwner()) : nullptr;
        const FCollisionQueryParams Query(SCENE_QUERY_STAT(NeonMeridianLanding), false, this);
        const FCollisionResponseParams Responses(Capsule->GetCollisionResponseToChannels());
        FHitResult Surface;
        const bool bFixedFloor = City && City->IsTraversalSurfaceIntact(Deck, Passage.DeckItem)
            && GetWorld()->SweepSingleByChannel(Surface, Before, Destination, Capsule->GetComponentQuat(),
                Capsule->GetCollisionObjectType(), Capsule->GetCollisionShape(), Query, Responses)
            && IsDeckContact(Surface);
        if (!bFixedFloor)
        {
            LogFlightEvent(TEXT("neon_meridian_landing_probe_missed"), GetAirspeedMps(),
                FString::Printf(TEXT("deck=%s item=%d observed=%s item=%d"),
                    *GetNameSafe(Deck), Passage.DeckItem, *GetNameSafe(Surface.GetComponent()), Surface.Item));
            FHitResult Replacement;
            if (Passage.LandingRoute == ENeonLandingRoute::Meridian && !Passage.bRedirectedLanding
                && Director->TryRedirectMeridianLanding(Before, Destination, Passage.Waypoints, Replacement))
            {
                Passage.Deck = Replacement.GetComponent();
                Passage.DeckItem = Replacement.Item;
                Passage.NextWaypoint = 0;
                Passage.bRedirectedLanding = true;
                NeonPursuitRemaining = FMath::Max(NeonPursuitRemaining, 1.6f);
            }
            else
            {
                FinishNeonPursuit(false);
            }
            return;
        }

        if (Desired.Z <= Surface.Location.Z + .25)
        {
            Desired = Surface.Location + FVector(0, 0, .15);
            bAtProbedContact = true;
        }
    }
    FHitResult Hit;
    SetActorLocation(Desired, true, &Hit, ETeleportType::None);
    FlightVelocity = (GetActorLocation() - Before) / StepSeconds;
    if (Hit.bBlockingHit)
    {
        const bool bLanded = bLandingLeg && IsDeckContact(Hit);
        if (!bLanded)
        {
            LogFlightEvent(TEXT("neon_passage_blocked"), GetAirspeedMps(),
                FString::Printf(TEXT("component=%s item=%d waypoint=%d penetration=%d"),
                    *GetNameSafe(Hit.GetComponent()), Hit.Item, Passage.NextWaypoint, Hit.bStartPenetrating));
        }
        FinishNeonPursuit(bLanded);
        return;
    }
    if (bAtProbedContact && GetActorLocation().Equals(Desired, .25))
    {
        FinishNeonPursuit(true);
        return;
    }
    if (GetActorLocation().Equals(Destination, 3.0))
    {
        if (bLastLeg)
        {
            // A disappeared floor may leave the intended position empty. Only contact can finish the ascent.
            FinishNeonPursuit(!Passage.bAssistedLanding);
            return;
        }
        ++Passage.NextWaypoint;
    }
    NeonPursuitRemaining = FMath::Max(0.f, NeonPursuitRemaining - float(StepSeconds));
    if (!IsNeonPursuing())
    {
        FinishNeonPursuit(false);
    }
}

void ARiverlightFlightSurveyor::FinishNeonPursuit(bool bReachedRange)
{
    NeonPursuitRemaining = 0.f;
    if (NeonFlightPassage)
    {
        const bool bAssistedLanding = NeonFlightPassage->bAssistedLanding;
        const ENeonLandingRoute Route = NeonFlightPassage->LandingRoute;
        const bool bGuardOnTouchdown = NeonFlightPassage->bRoofGuardHeld;
        const TCHAR* LandingEvent = Route == ENeonLandingRoute::EastRoof ? TEXT("neon_grid_roof_approach_end")
            : Route == ENeonLandingRoute::EastGrid ? TEXT("neon_grid_approach_end") : TEXT("neon_meridian_ascent_end");
        const TOptional<FVector> QueuedAscentAim = NeonFlightPassage->QueuedAscentAim;
        NeonFlightPassage.Reset();
        bReachedNeonPursuitRange = false;
        if (bAssistedLanding && bReachedRange)
        {
            FinishLanding();
            LogFlightEvent(LandingEvent, 0.0, TEXT("deck_contact"));
            if (auto* Combat = NeonCombat.Get(); bGuardOnTouchdown && Combat)
            {
                Combat->SetGuard(true);
                if (Combat->IsGuardHeld())
                {
                    LogFlightEvent(TEXT("neon_grid_roof_guard_ready"), 0.0, TEXT("deck_contact"));
                }
            }
            if (QueuedAscentAim && !bBrakeHeld && !IsNeonXRActive() && !TryStartNeonLandingPassage(*QueuedAscentAim, ENeonLandingRoute::EastGrid))
            {
                LogFlightEvent(TEXT("neon_grid_approach_queue_spent"), 0.0, TEXT("unavailable"));
            }
            return;
        }
        FlightVelocity = FVector::ZeroVector;
        if (bAssistedLanding)
        {
            LogFlightEvent(LandingEvent, 0.0, TEXT("interrupted"));
            return;
        }
        if (auto* Director = NeonBattleDirector.Get())
        {
            Director->FinishAirDriveOpening(bReachedRange);
        }
        LogFlightEvent(TEXT("neon_opening_end"), 0.0, bReachedRange ? TEXT("crossed") : TEXT("interrupted"));
        if (bReachedRange && QueuedAscentAim && !bBrakeHeld && !IsNeonXRActive()
            && !TryStartNeonLandingPassage(*QueuedAscentAim))
        {
            LogFlightEvent(TEXT("neon_meridian_ascent_queue_spent"), 0.0, TEXT("unavailable"));
        }
        return;
    }
    bReachedNeonPursuitRange = bReachedRange;
    if (auto* Director = NeonBattleDirector.Get())
    {
        Director->FinishPursuit(bReachedRange);
    }
    if (!bReachedRange)
    {
        FlightVelocity = FVector::ZeroVector;
    }
    PulseNeonBattleCamera(bReachedRange ? 7.f : 0.f);
    LogFlightEvent(TEXT("neon_pursuit_end"), GetAirspeedMps(), bReachedRange ? TEXT("in_range") : TEXT("interrupted"));
}

void ARiverlightFlightSurveyor::StepNeonBattleLaunch(double StepSeconds)
{
    const UCapsuleComponent* Body = GetCapsuleComponent();
    const double Ceiling = 16500.0 + Body->GetScaledCapsuleHalfHeight();
    const FVector Before = GetActorLocation();
    FlightVelocity.Z -= 1250.0 * StepSeconds;
    const FVector Displacement = FlightVelocity * StepSeconds;
    const FVector Desired(Before.X + Displacement.X, Before.Y + Displacement.Y,
        FMath::Min(Before.Z + Displacement.Z, Ceiling));
    FHitResult Hit;
    SetActorLocation(Desired, true, &Hit, ETeleportType::None);
    if (Hit.bBlockingHit && FMath::Abs(Hit.ImpactNormal.Z) < .65)
    {
        if (auto* Director = NeonBattleDirector.Get())
        {
            const FVector Forward = FlightVelocity.GetSafeNormal();
            const FVector BeyondWall = Desired + Forward * (Body->GetScaledCapsuleRadius() + 95.0);
            if (Director->TryBreakAlongPilotLaunch(Before, BeyondWall, static_cast<float>(FlightVelocity.Size())))
            {
                SetActorLocation(Desired, true, &Hit, ETeleportType::None);
            }
        }
    }
    if (Hit.bBlockingHit)
    {
        const FVector Normal = Hit.Normal.GetSafeNormal();
        const double IntoSurface = FMath::Min(0.0, FVector::DotProduct(FlightVelocity, Normal));
        FlightVelocity -= Normal * IntoSurface;
        if (IntoSurface < -1400.0)
        {
            PulseNeonBattleCamera(9.f);
            NeonLaunchRemaining = FMath::Min(NeonLaunchRemaining, .16f);
        }
    }
    if (Desired.Z >= Ceiling)
    {
        FlightVelocity.Z = FMath::Min(0.0, FlightVelocity.Z);
    }
    FlightVelocity *= FMath::Exp(-.58 * StepSeconds);
    NeonLaunchRemaining = FMath::Max(0.f, NeonLaunchRemaining - static_cast<float>(StepSeconds));
    if (!IsNeonBattleLaunched())
    {
        if (bInFlight)
        {
            FlightVelocity = FlightVelocity.GetClampedToMaxSize(2100.0);
        }
        else
        {
            RestoreWalkingPose();
            GetCharacterMovement()->SetMovementMode(MOVE_Falling);
            GetCharacterMovement()->Velocity = FlightVelocity.GetClampedToMaxSize(950.0);
            FlightVelocity = FVector::ZeroVector;
        }
    }
}

void ARiverlightFlightSurveyor::StepFlight(double StepSeconds)
{
    SimulationSeconds += StepSeconds;
    const FVector Before = GetActorLocation();
    const double HeightLimit = (bNeonBattleFlight ? 16500.0 : MaxFlightHeightCm)
        + GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    const bool bVR = IsNeonXRActive();
    const double Cruise = bVR ? 1120.0 : bNeonBattleFlight ? 2450.0 : CruiseSpeed;
    const double Boost = bVR ? 2360.0 : bNeonBattleFlight ? 5850.0 : BoostSpeed;
    const double Thrust = bVR ? 2000.0 : bNeonBattleFlight ? 4800.0 : ThrustAcceleration;
    const double Vertical = bVR ? 1800.0 : bNeonBattleFlight ? 5300.0 : VerticalAcceleration;
    const double Climb = bVR ? 720.0 : bNeonBattleFlight ? 2050.0 : ClimbSpeed;
    FVector PlanarVelocity(FlightVelocity.X, FlightVelocity.Y, 0);
    const double PreviousSpeed = PlanarVelocity.Size();
    const FVector Direction = (GetViewAxis(EAxis::X) * ForwardInput + GetViewAxis(EAxis::Y) * RightInput).GetClampedToMaxSize(1.0);
    const bool bWantsDirection = !Direction.IsNearlyZero(0.01);
    const bool bCanThrust = !bTakingOff && !bLandingAssist && !bBrakeHeld && bWantsDirection;
    const bool bCanBoost = bCanThrust && (bBoostHeld || bNeonXRBoost);
    auto* Director = NeonBattleDirector.Get();
    FVector CarryVelocity = FVector::ZeroVector;
    const bool bAirFollow = !bVR && Director && !bWantsDirection && !bTakingOff && !bLandingAssist
        && !bBrakeHeld && !bClimbHeld && !bDescentHeld && Director->ReadAirFollowVelocity(Before, CarryVelocity);
    const FVector TargetPlanar = bAirFollow ? FVector(CarryVelocity.X, CarryVelocity.Y, 0.0)
        : bCanThrust ? Direction * (bCanBoost ? Boost : Cruise) : FVector::ZeroVector;
    const bool bMeasuringBrake = bBrakeHeld && !bTakingOff;
    const bool bMeasuringCoast = !bBrakeHeld && !bTakingOff && !bWantsDirection && !bLandingAssist && !bAirFollow;
    if (bMeasuringBrake)
    {
        BeginPlanarStop(BrakeStop, TEXT("brake_start"), PreviousSpeed);
    }
    else
    {
        BrakeStop.bInProgress = false;
    }
    if (bMeasuringCoast)
    {
        BeginPlanarStop(CoastStop, TEXT("coast_start"), PreviousSpeed);
    }
    else
    {
        CoastStop.bInProgress = false;
    }

    const double Acceleration = bAirFollow ? 19600.0 : bBrakeHeld || bLandingAssist
        ? (bNeonBattleFlight ? 13300.0 : BrakeDeceleration)
        : (PreviousSpeed > TargetPlanar.Size() ? (bNeonBattleFlight ? 5700.0 : CoastDeceleration) : Thrust);
    FVector Displacement = RiverlightFlightDynamics::ApproachVelocity(PlanarVelocity, TargetPlanar, Acceleration, StepSeconds);
    double DesiredVerticalSpeed = 0.0;
    if (bAirFollow)
    {
        DesiredVerticalSpeed = CarryVelocity.Z;
    }
    else if (bTakingOff)
    {
        const double RemainingLift = FMath::Max(0.0, TakeoffTargetZ - Before.Z);
        DesiredVerticalSpeed = FMath::Min(Climb, FMath::Sqrt(2.0 * Vertical * RemainingLift));
    }
    else if (bClimbHeld || NeonXRVertical > .2f)
    {
        DesiredVerticalSpeed = Climb;
    }
    else if (bDescentHeld || NeonXRVertical < -.2f)
    {
        DesiredVerticalSpeed = bVR ? -690.0 : bNeonBattleFlight ? -1850.0 : -DescentSpeed;
    }
    else if (bLandingAssist && bLandingFloorAvailable && PreviousSpeed <= LandingHorizontalSpeed)
    {
        DesiredVerticalSpeed = -LandingDescentSpeed;
    }

    FVector VerticalVelocity(0, 0, FlightVelocity.Z);
    Displacement.Z = RiverlightFlightDynamics::ApproachVelocity(VerticalVelocity, FVector(0, 0, DesiredVerticalSpeed),
        bAirFollow ? 14400.0 : Vertical, StepSeconds).Z;
    const double Ceiling = bTakingOff ? TakeoffTargetZ : HeightLimit;
    if (Displacement.Z > Ceiling - Before.Z)
    {
        Displacement.Z = FMath::Max(0.0, Ceiling - Before.Z);
        VerticalVelocity.Z = 0.0;
    }
    FlightVelocity = PlanarVelocity + VerticalVelocity;
    if (bAirFollow && !Director->CanAdvancePursuit(Before, Before + Displacement))
    {
        Director->CancelJuggle();
        Director->FinishPursuit(false);
        FlightVelocity = FVector::ZeroVector;
        return;
    }
    SweepFlight(Displacement, StepSeconds, bAirFollow);
    if (!bInFlight)
    {
        return;
    }

    if (bTakingOff && GetActorLocation().Z >= TakeoffTargetZ - 0.5)
    {
        bTakingOff = false;
        FlightVelocity.Z = 0.0;
        LogFlightEvent(TEXT("hover"), GetAirspeedMps());
    }
    if (!bCanBoost)
    {
        bReportedBoostPeak = false;
    }
    else if (!bReportedBoostPeak && FlightVelocity.Size2D() >= BoostSpeed - 1.0)
    {
        bReportedBoostPeak = true;
        LogFlightEvent(TEXT("boost_peak"), GetAirspeedMps());
    }
    SamplePlanarStop(BrakeStop, TEXT("brake_stop"), BrakeDeceleration, PreviousSpeed, Before, StepSeconds);
    SamplePlanarStop(CoastStop, TEXT("coast_stop"), CoastDeceleration, PreviousSpeed, Before, StepSeconds);
}

void ARiverlightFlightSurveyor::SweepFlight(const FVector& Displacement, double StepSeconds, bool bAirFollow)
{
    const FVector Start = GetActorLocation();
    FHitResult Hit;
    const bool bMoving = !Displacement.IsNearlyZero(UE_SMALL_NUMBER);
    if (bMoving)
    {
        SetActorLocation(Start + Displacement, true, &Hit, ETeleportType::None);
    }
    if (auto* Director = NeonBattleDirector.Get(); Director && Director->HasActiveBoostKick())
    {
        Director->SampleBoostKick(Start, GetActorLocation(), Hit.bBlockingHit, StepSeconds);
    }
    if (!bMoving)
    {
        return;
    }
    if (!bReportedFarSide && GetActorLocation().X >= FarShoreX)
    {
        bReportedFarSide = true;
        LogFlightEvent(TEXT("far_side"), GetAirspeedMps());
    }
    if (!Hit.bBlockingHit)
    {
        return;
    }

    if (bAirFollow)
    {
        if (auto* Director = NeonBattleDirector.Get())
        {
            Director->CancelJuggle();
            Director->FinishPursuit(false);
        }
        FlightVelocity = FVector::ZeroVector;
        return;
    }

    const bool bWalkable = GetCharacterMovement()->IsWalkable(Hit);
    const double ImpactSpeed = FMath::Max(0.0, -FVector::DotProduct(FlightVelocity, Hit.ImpactNormal)) * 0.01;
    if (SimulationSeconds - LastCollisionSeconds >= 0.35)
    {
        LastCollisionSeconds = SimulationSeconds;
        LogFlightEvent(TEXT("collision"), GetAirspeedMps(), FString::Printf(TEXT("surface=%s normal_speed_mps=%.3f"),
            bWalkable ? TEXT("walkable") : TEXT("steep"), ImpactSpeed));
    }
    if (bWalkable && !Hit.bStartPenetrating && FlightVelocity.Z <= 0.0
        && FlightVelocity.Size2D() <= LandingHorizontalSpeed && (bDescentHeld || NeonXRVertical < -.2f || bLandingAssist))
    {
        FinishLanding();
        return;
    }

    const FVector Normal = Hit.Normal.GetSafeNormal();
    FlightVelocity -= Normal * FMath::Min(0.0, FVector::DotProduct(FlightVelocity, Normal));
    const FVector Slide = FVector::VectorPlaneProject(Displacement * (1.0 - Hit.Time), Normal);
    if (!Slide.IsNearlyZero())
    {
        FHitResult SlideHit;
        SetActorLocation(GetActorLocation() + Slide, true, &SlideHit, ETeleportType::None);
        if (SlideHit.bBlockingHit)
        {
            const FVector SlideNormal = SlideHit.Normal.GetSafeNormal();
            FlightVelocity -= SlideNormal * FMath::Min(0.0, FVector::DotProduct(FlightVelocity, SlideNormal));
        }
    }
    if (bTakingOff && Normal.Z < -0.3)
    {
        bTakingOff = false;
        LogFlightEvent(TEXT("hover"), GetAirspeedMps(), TEXT("reason=ceiling"));
    }
}

void ARiverlightFlightSurveyor::FinishLanding()
{
    bUsedNeonWallRebound = false;
    bUsedNeonWallRun = false;
    const double EntrySpeed = GetAirspeedMps();
    const bool bWasAssisted = bLandingAssist && !bDescentHeld;
    bInFlight = bTakingOff = bLandingAssist = bLandingFloorAvailable = false;
    FlightVelocity = FVector::ZeroVector;
    BrakeStop.bInProgress = CoastStop.bInProgress = false;
    bLandedOnFarSide = GetActorLocation().X >= FarShoreX;
    LandedPosition = GetActorLocation();
    bWaitingForGroundWalk = true;
    ClearFlightInput();
    RestoreWalkingPose();
    GetCharacterMovement()->SetMovementMode(MOVE_Walking);
    LogFlightEvent(TEXT("land"), EntrySpeed, FString::Printf(TEXT("side=%s mode=walking reason=%s"),
        bLandedOnFarSide ? TEXT("far") : TEXT("near"), bWasAssisted ? TEXT("assist") : TEXT("manual")));
}

void ARiverlightFlightSurveyor::BeginPlanarStop(FPlanarStop& Stop, const TCHAR* Event, double EntrySpeed)
{
    if (!Stop.bInProgress && EntrySpeed >= 1.0)
    {
        Stop.bInProgress = true;
        Stop.EntryMps = EntrySpeed * 0.01;
        Stop.DurationSeconds = Stop.DistanceM = 0.0;
        LogFlightEvent(Event, Stop.EntryMps);
    }
}

void ARiverlightFlightSurveyor::SamplePlanarStop(FPlanarStop& Stop, const TCHAR* Event, double Deceleration,
    double PreviousSpeed, const FVector& PositionBefore, double StepSeconds)
{
    if (!Stop.bInProgress)
    {
        return;
    }
    Stop.DistanceM += FVector::Dist2D(PositionBefore, GetActorLocation()) * 0.01;
    Stop.DurationSeconds += FMath::Min(StepSeconds, PreviousSpeed / Deceleration);
    if (FlightVelocity.SizeSquared2D() <= UE_SMALL_NUMBER)
    {
        Stop.bInProgress = false;
        Stop.LastDistanceM = Stop.DistanceM;
        Stop.LastEntryMps = Stop.EntryMps;
        LogFlightEvent(Event, GetAirspeedMps(), FString::Printf(TEXT("distance_m=%.4f entry_mps=%.3f duration_s=%.4f"),
            Stop.LastDistanceM, Stop.LastEntryMps, Stop.DurationSeconds));
    }
}

void ARiverlightFlightSurveyor::RefreshFlightPose(float DeltaSeconds)
{
    const double Pace = FMath::Clamp(FlightVelocity.Size2D() / (bNeonBattleFlight ? 5850.0 : BoostSpeed), 0.0, 1.0);
    const FVector Planar(FlightVelocity.X, FlightVelocity.Y, 0);
    const auto* Director = NeonBattleDirector.Get();
    FVector RailAim;
    const bool bRailWindup = Director && !IsNeonXRActive() && Director->TryGetRailWindupDirection(RailAim);
    const double Heading = bRailWindup ? RailAim.Rotation().Yaw
        : Pace > 0.04 ? Planar.Rotation().Yaw : GetViewAxis(EAxis::X).Rotation().Yaw;
    SetActorRotation(FMath::RInterpTo(GetActorRotation(), FRotator(0, Heading, 0), DeltaSeconds, 5.0f));

    FlightTilt = FMath::FInterpTo(FlightTilt, bRailWindup ? 0.f : static_cast<float>(-64.0 * FMath::Sqrt(Pace)), DeltaSeconds, 6.0f);
    FlightBank = FMath::FInterpTo(FlightBank, bRailWindup ? 0.f : static_cast<float>(-RightInput * Pace * 22.0), DeltaSeconds, 5.0f);
    const FQuat Lean = FRotator(FlightTilt, 0.0, FlightBank).Quaternion();
    const FVector MeshPivot(0, 0, 86);
    GetMesh()->SetRelativeRotation(Lean * GroundMeshRotation);
    GetMesh()->SetRelativeLocation(GroundMeshLocation + MeshPivot - Lean.RotateVector(MeshPivot));
    const float AirArmLength = GroundArmLength + (bSparringCamera ? 125.f : 80.f) + Pace * 95.f;
    const FVector AirOffset = GroundCameraOffset + (bSparringCamera ? FVector(0, 118, -12) : FVector(0, 4, 30));
    Boom->TargetArmLength = FMath::FInterpTo(Boom->TargetArmLength, AirArmLength, DeltaSeconds, 4.0f);
    Boom->SocketOffset = FMath::VInterpTo(Boom->SocketOffset, AirOffset, DeltaSeconds, 4.0f);
    Camera->SetFieldOfView(FMath::FInterpTo(Camera->FieldOfView, GroundCameraFov + 7.0f * Pace + NeonCameraPulse, DeltaSeconds, 4.0f));
}

void ARiverlightFlightSurveyor::RestoreWalkingPose()
{
    FlightTilt = FlightBank = 0.f;
    GetMesh()->SetRelativeLocationAndRotation(GroundMeshLocation, GroundMeshRotation);
    if (FlightPose)
    {
        GetMesh()->SetAnimationMode(EAnimationMode::AnimationBlueprint);
    }
    Boom->TargetArmLength = GroundArmLength;
    Boom->SocketOffset = GroundCameraOffset;
    Camera->SetFieldOfView(GroundCameraFov);
}

void ARiverlightFlightSurveyor::ResetFlight()
{
    ReturnToLaunch(TEXT("user"));
}

void ARiverlightFlightSurveyor::ReturnToLaunch(const TCHAR* Reason)
{
    bUsedNeonWallRebound = false;
    bUsedNeonWallRun = bUsedNeonLedge = bUsedNeonRecoveryGrip = false;
    NeonRecoveryGripUntil = -1.0;
    FinishNeonWallRun(false);
    bInFlight = bTakingOff = bLandingAssist = bLandingFloorAvailable = false;
    bReportedBoostPeak = bReportedFarSide = bLandedOnFarSide = bWaitingForGroundWalk = false;
    FlightVelocity = FVector::ZeroVector;
    NeonLaunchRemaining = NeonCameraPulse = 0.f;
    NeonSidestepReadyAt = 0.0;
    if (bNeonXRRequested && NeonXR)
    {
        NeonXR->RecenterCombatYaw();
    }
    bReachedNeonPursuitRange = false;
    BrakeStop = {};
    CoastStop = {};
    ClearFlightInput();
    StopJumping();
    RestoreWalkingPose();
    GetCharacterMovement()->StopMovementImmediately();
    const FVector Start = bNeonBattleFlight
        ? FVector(0, 0, GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 4.0)
        : LaunchPosition;
    const FRotator Facing = bNeonBattleFlight ? GetNeonLaunchFacing() : FRotator::ZeroRotator;
    SetActorLocationAndRotation(Start, Facing, false, nullptr, ETeleportType::TeleportPhysics);
    if (AController* Driver = GetController())
    {
        Driver->SetControlRotation(Facing);
    }
    GetCharacterMovement()->SetMovementMode(MOVE_Walking);
    LogFlightEvent(TEXT("reset"), 0.0, FString::Printf(TEXT("reason=%s"), Reason));
}

void ARiverlightFlightSurveyor::LogFlightEvent(const TCHAR* Event, double SpeedMps, const FString& Details) const
{
    const FVector Position = GetActorLocation();
    UE_LOG(LogRiverlightFlight, Display, TEXT("Riverlight flight event=%s x_cm=%.2f y_cm=%.2f z_cm=%.2f speed_mps=%.3f alt_m=%.3f %s"),
        Event, Position.X, Position.Y, Position.Z, SpeedMps, GetHeightM(), *Details);
}
