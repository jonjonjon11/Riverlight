#include "RiverlightTrackedXR.h"

#include "RiverlightFlightSurveyor.h"
#include "RiverlightMeridianPilotStyle.h"

#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"
#include "IXRTrackingSystem.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"
#include "MotionControllerComponent.h"
#include "StereoRendering.h"
#include "UObject/UObjectGlobals.h"

DEFINE_LOG_CATEGORY_STATIC(LogRiverlightTrackedXR, Log, All);

namespace
{
constexpr double StartupWaitSeconds = 6.0;
constexpr double TrackingLossGraceSeconds = 0.45;

template <typename T>
T* CreatePart(AActor& Owner, USceneComponent& Parent, FName Name)
{
    auto* Part = NewObject<T>(&Owner, MakeUniqueObjectName(&Owner, T::StaticClass(), Name), RF_Transient);
    Owner.AddInstanceComponent(Part);
    Part->SetupAttachment(&Parent);
    return Part;
}

template <typename T>
void DestroyPart(TObjectPtr<T>& Part)
{
    if (IsValid(Part.Get()))
    {
        Part->DestroyComponent();
    }
    Part = nullptr;
}

bool IsStereoEnabled()
{
    return GEngine && GEngine->StereoRenderingDevice.IsValid() && GEngine->StereoRenderingDevice->IsStereoEnabled();
}

bool RequestMonoView()
{
    if (IsStereoEnabled())
    {
        GEngine->StereoRenderingDevice->EnableStereo(false);
    }
    return !IsStereoEnabled();
}

const TCHAR* FloorOriginName(EHMDTrackingOrigin::Type Origin)
{
    if (Origin == EHMDTrackingOrigin::LocalFloor) { return TEXT("local_floor"); }
    if (Origin == EHMDTrackingOrigin::Stage) { return TEXT("stage"); }
    return nullptr;
}

bool HasFullTracking(const UMotionControllerComponent* Grip)
{
    return Grip && Grip->IsTracked() && Grip->CurrentTrackingStatus == ETrackingStatus::Tracked
        && !Grip->GetComponentTransform().ContainsNaN();
}

// Keep the sign and backing at the same stereo depth even when the player turns.
UStaticMeshComponent* AddXRPlate(ACharacter& Owner, UTextRenderComponent& Label)
{
    if (auto* Ink = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/EngineMaterials/UnlitText.UnlitText")))
    {
        Label.SetTextMaterial(Ink);
    }
    Label.SetVerticalAlignment(EVRTA_TextCenter);
    auto* Box = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
    auto* Surface = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Riverlight/Art/Cyberspace/M_SectorEmitter.M_SectorEmitter"));
    if (!Box || !Surface) { return nullptr; }
    auto* Plate = CreatePart<UStaticMeshComponent>(Owner, Label, TEXT("LinkReadoutBacking"));
    Plate->SetStaticMesh(Box);
    Plate->SetRelativeLocation(FVector(-1.2, 0., 0.));
    Plate->SetCanEverAffectNavigation(false);
    Plate->SetCollisionProfileName(TEXT("NoCollision"));
    Plate->SetGenerateOverlapEvents(false);
    Plate->SetCastShadow(false);
    Plate->SetHiddenInGame(true);
    auto* Tint = UMaterialInstanceDynamic::Create(Surface, Plate);
    Tint->SetVectorParameterValue(TEXT("Color"), FLinearColor(.001f, .005f, .012f));
    Plate->SetMaterial(0, Tint);
    Plate->RegisterComponent();
    return Plate;
}

void FitXRPlate(UTextRenderComponent& Label, UStaticMeshComponent* Plate)
{
    if (!Plate) { return; }
    const FVector Size = Label.GetTextLocalSize();
    Plate->SetRelativeScale3D(FVector(.004, (Size.Y + 9.) / 100., (Size.Z + 4.) / 100.));
}
}

URiverlightTrackedXR::URiverlightTrackedXR()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = false;
    PrimaryComponentTick.TickGroup = TG_PostPhysics;
}

bool URiverlightTrackedXR::Initialize(bool bForNeonCombat)
{
    if (TrackingOrigin)
    {
        return true;
    }

    auto* Character = Cast<ACharacter>(GetOwner());
    const UWorld* World = GetWorld();
    const auto* Controller = Character ? Cast<APlayerController>(Character->GetController()) : nullptr;
    if (!World || World->GetNetMode() != NM_Standalone || !Controller || !Controller->IsLocalController()
        || !Character->GetRootComponent() || !Character->GetCapsuleComponent())
    {
        return false;
    }

    bNeonCombat = bForNeonCombat;
    TrackingOrigin = CreatePart<USceneComponent>(*Character, *Character->GetRootComponent(), TEXT("OpenXRFloor"));
    TrackingOrigin->SetUsingAbsoluteRotation(true);
    TrackingOrigin->SetRelativeRotation(FRotator(0.0, Character->GetActorRotation().Yaw, 0.0));
    TrackingOrigin->SetRelativeLocation(FVector(0.0, 0.0, -Character->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight()));
    TrackingOrigin->RegisterComponent();

    HeadCamera = CreatePart<UCameraComponent>(*Character, *TrackingOrigin, TEXT("OpenXRHead"));
    HeadCamera->SetAutoActivate(false);
    HeadCamera->bUsePawnControlRotation = false;
    HeadCamera->bLockToHmd = true;
    HeadCamera->RegisterComponent();

    ControlGuide = CreatePart<UTextRenderComponent>(*Character, *HeadCamera, TEXT("OpenXRControlGuide"));
    ControlGuide->SetRelativeLocation(bNeonCombat ? FVector(205.0, 0.0, -71.0) : FVector(170.0, 0.0, -36.0));
    ControlGuide->SetRelativeRotation(FRotator(0.0, 180.0, 0.0));
    ControlGuide->SetHorizontalAlignment(EHTA_Center);
    ControlGuide->SetWorldSize(bNeonCombat ? 5.2f : 3.8f);
    ControlGuide->SetCastShadow(false);
    ControlGuide->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    ControlGuide->SetHiddenInGame(true);
    ControlGuide->RegisterComponent();
    if (bNeonCombat)
    {
        GuidePlate = AddXRPlate(*Character, *ControlGuide);
        CombatReadout = CreatePart<UTextRenderComponent>(*Character, *HeadCamera, TEXT("NeonCombatReadout"));
        CombatReadout->SetRelativeLocation(FVector(205, 0, -37));
        CombatReadout->SetRelativeRotation(FRotator(0, 180, 0));
        CombatReadout->SetHorizontalAlignment(EHTA_Center);
        CombatReadout->SetWorldSize(4.6f);
        CombatReadout->SetCastShadow(false);
        CombatReadout->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        CombatReadout->SetHiddenInGame(true);
        CombatReadout->RegisterComponent();
        ReadoutPlate = AddXRPlate(*Character, *CombatReadout);
    }

    LeftGrip = CreatePart<UMotionControllerComponent>(*Character, *TrackingOrigin, TEXT("OpenXRLeftGrip"));
    RightGrip = CreatePart<UMotionControllerComponent>(*Character, *TrackingOrigin, TEXT("OpenXRRightGrip"));
    LeftGrip->SetTrackingMotionSource(TEXT("LeftGrip"));
    RightGrip->SetTrackingMotionSource(TEXT("RightGrip"));
    for (UMotionControllerComponent* Grip : {LeftGrip.Get(), RightGrip.Get()})
    {
        Grip->SetAssociatedPlayerIndex(0);
        Grip->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Grip->SetCanEverAffectNavigation(false);
        Grip->RegisterComponent();
        AddTickPrerequisiteComponent(Grip);
    }

    if (auto* Sphere = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere")))
    {
        LeftVisual = CreatePart<UStaticMeshComponent>(*Character, *LeftGrip, TEXT("OpenXRLeftMarker"));
        RightVisual = CreatePart<UStaticMeshComponent>(*Character, *RightGrip, TEXT("OpenXRRightMarker"));
        for (UStaticMeshComponent* Visual : {LeftVisual.Get(), RightVisual.Get()})
        {
            Visual->SetStaticMesh(Sphere);
            Visual->SetRelativeScale3D(bNeonCombat ? FVector(.20, .112, .109) : FVector(.12, .08, .09));
            Visual->SetCanEverAffectNavigation(false);
            Visual->SetCollisionProfileName(TEXT("NoCollision"));
            Visual->SetGenerateOverlapEvents(false);
            Visual->SetCastShadow(false);
            Visual->SetHiddenInGame(true);
            Visual->RegisterComponent();
        }
        if (bNeonCombat)
        {
            auto* Alloy = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Riverlight/Art/Cyberspace/M_SectorAlloy.M_SectorAlloy"));
            auto* Emission = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Riverlight/Art/Cyberspace/M_SectorEmitter.M_SectorEmitter"));
            auto* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
            if (Alloy && Emission && Cube)
            {
                for (auto* Hand : {LeftVisual.Get(), RightVisual.Get()})
                {
                    auto* Paint = UMaterialInstanceDynamic::Create(Alloy, Hand);
                    Paint->SetVectorParameterValue(TEXT("Color"), RiverlightMeridianPilotStyle::Shell);
                    Paint->SetScalarParameterValue(TEXT("Metallic"), .72f);
                    Hand->SetMaterial(0, Paint);

                    auto* Trim = CreatePart<UStaticMeshComponent>(*Character, *Hand, TEXT("NeonGripTrim"));
                    Trim->SetStaticMesh(Cube);
                    Trim->SetRelativeLocation(FVector(4.5, 0, 44));
                    Trim->SetRelativeScale3D(FVector(.37, .56, .13));
                    Trim->SetCollisionProfileName(TEXT("NoCollision"));
                    Trim->SetCastShadow(false);
                    auto* Glow = UMaterialInstanceDynamic::Create(Emission, Trim);
                    Glow->SetVectorParameterValue(TEXT("Color"), RiverlightMeridianPilotStyle::Optic);
                    Trim->SetMaterial(0, Glow);
                    Trim->SetHiddenInGame(true);
                    Trim->RegisterComponent();
                    CombatHandTrim.Add(Trim);
                }
            }
        }
    }

    State = EState::Waiting;
    StateStartedAt = FPlatformTime::Seconds();
    Status = TEXT("Waiting for OpenXR | desktop view available");
    SetComponentTickEnabled(true);
    LogState(TEXT("waiting"), bNeonCombat ? TEXT("timeout_s=16.0") : TEXT("timeout_s=6.0"));
    return true;
}

bool URiverlightTrackedXR::IsActive() const
{
    return State == EState::Active;
}

bool URiverlightTrackedXR::ShouldHoldStandingInput() const
{
    return State == EState::Lost;
}

bool URiverlightTrackedXR::TryGetCameraView(float DeltaTime, FMinimalViewInfo& OutView) const
{
    if (IsActive() && HeadCamera)
    {
        HeadCamera->GetCameraView(DeltaTime, OutView);
        LastTrackedView = OutView;
        bHasTrackedView = true;
        return true;
    }
    if (ShouldHoldStandingInput() && bHasTrackedView)
    {
        OutView = LastTrackedView;
        return true;
    }
    return false;
}

bool URiverlightTrackedXR::TryGetTrackingOriginTransform(FTransform& OutTransform) const
{
    if (!IsActive() || !TrackingOrigin)
    {
        return false;
    }
    OutTransform = TrackingOrigin->GetComponentTransform();
    return !OutTransform.ContainsNaN();
}

bool URiverlightTrackedXR::TryGetHandTransform(bool bRight, FTransform& OutTransform) const
{
    const auto* Grip = bRight ? RightGrip.Get() : LeftGrip.Get();
    if (!IsActive() || !HasFullTracking(Grip))
    {
        return false;
    }
    OutTransform = Grip->GetComponentTransform();
    return true;
}

bool URiverlightTrackedXR::TryGetCombatHead(FTransform& OutTransform) const
{
    if (!bNeonCombat || !IsActive() || !TrackingOrigin)
    {
        return false;
    }
    const FTransform& Frame = TrackingOrigin->GetComponentTransform();
    OutTransform = FTransform(Frame.GetRotation() * CombatOrientationLocal,
        Frame.TransformPositionNoScale(CombatHeadLocal));
    return true;
}

void URiverlightTrackedXR::SnapCombatTurn(double Degrees)
{
    if (!bNeonCombat || !IsActive())
    {
        return;
    }
    const FQuat Before = TrackingOrigin->GetComponentQuat();
    const FQuat After = FQuat(FVector::UpVector, FMath::DegreesToRadians(Degrees)) * Before;
    const FVector HeadXY(CombatHeadLocal.X, CombatHeadLocal.Y, 0);
    const FVector PivotCorrection = Before.RotateVector(HeadXY) - After.RotateVector(HeadXY);
    CombatFloorOffset += PivotCorrection;
    TrackingOrigin->SetWorldRotation(After);
    TrackingOrigin->AddWorldOffset(PivotCorrection);
}

void URiverlightTrackedXR::RecenterCombatYaw()
{
    if (!bNeonCombat || !TrackingOrigin)
    {
        return;
    }
    TrackingOrigin->SetWorldRotation(FRotator::ZeroRotator);
    CombatFloorOffset = FVector(-CombatHeadLocal.X, -CombatHeadLocal.Y, 0);
}

void URiverlightTrackedXR::UpdateCombatReadout(int32 Integrity, int32 Hostiles, bool bHoldingHostile, int32 RailCharge,
    int32 HostileImpactPercent, const TCHAR* DojoCue)
{
    if (!CombatReadout || !IsActive())
    {
        return;
    }
    FString Next = Integrity <= 0 ? FString(TEXT("SIGNAL LOST   |   B to restart"))
        : bHoldingHostile ? FString(TEXT("HOSTILE HELD   |   Release grip to throw"))
        : FString::Printf(TEXT("INTEGRITY %d   |   HOSTILES %d   |   RAIL %d%%"), Integrity, Hostiles, RailCharge);
    if (Integrity > 0 && !bHoldingHostile && HostileImpactPercent >= 0)
    {
        Next += FString::Printf(TEXT("\nLAST HOSTILE IMPACT %d%%"), HostileImpactPercent);
    }
    if (const auto* Pilot = Cast<ARiverlightFlightSurveyor>(GetOwner()); Integrity > 0 && Pilot)
    {
        const int32 ChiPercent = Pilot->GetNeonXRChiPercent();
        if (ChiPercent >= 0)
        {
            Next += FString::Printf(TEXT("\nCHI %d%%   |   Release A"), ChiPercent);
        }
    }
    if (Integrity > 0 && DojoCue)
    {
        FString Hint(DojoCue);
        if (Hint.Contains(TEXT("pursue"))) { Hint = TEXT("Launch confirmed  |  Left Y/B: pursue"); }
        else if (Hint.Contains(TEXT("re-hit"))) { Hint = TEXT("Tracked punch or right trigger: re-hit"); }
        else if (Hint.Contains(TEXT("stick"))) { Hint = TEXT("Right stick click without left grip: slam"); }
        else if (Hint.Contains(TEXT("launch"))) { Hint = TEXT("Rising punch or upward weapon swing: launch"); }
        Next += FString::Printf(TEXT("\nDOJO  |  %s"), *Hint);
    }
    if (Next != CombatReadoutText)
    {
        CombatReadoutText = Next;
        CombatReadout->SetText(FText::FromString(Next));
        FitXRPlate(*CombatReadout, ReadoutPlate);
        CombatReadout->SetTextRenderColor(Integrity <= 0 ? FColor(255, 104, 114) : FColor(187, 237, 250));
    }
    if (CombatReadout->bHiddenInGame)
    {
        CombatReadout->SetHiddenInGame(false, true);
    }
}

void URiverlightTrackedXR::UpdateCombatFloor(ACharacter& Character, const FVector& HeadLocal)
{
    const double HalfHeight = Character.GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    const FVector Before = Character.GetActorLocation();
    FVector Offset = CombatFloorOffset + TrackingOrigin->GetComponentQuat().RotateVector(FVector(HeadLocal.X, HeadLocal.Y, 0));
    if (Offset.SizeSquared() > FMath::Square(3.0))
    {
        const FVector Step = Offset.GetClampedToMaxSize(34.0);
        FHitResult Hit;
        Character.SetActorLocation(Before + Step, true, &Hit, ETeleportType::None);
        const FVector Travel = Character.GetActorLocation() - Before;
        CombatFloorOffset -= Travel;
        if (Hit.bBlockingHit)
        {
            const FVector AwayFromWall = Hit.Normal.GetSafeNormal2D();
            const double Unreached = FVector::DotProduct(Offset - Travel, AwayFromWall);
            CombatFloorOffset -= AwayFromWall * FMath::Min(0., Unreached);
        }
    }
    CombatFloorOffset.Z = 0.0;
    TrackingOrigin->SetWorldLocation(Character.GetActorLocation() - FVector(0, 0, HalfHeight) + CombatFloorOffset);
}

void URiverlightTrackedXR::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction)
{
    Super::TickComponent(DeltaTime, TickType, TickFunction);
    if (State == EState::Unavailable || !GetWorld())
    {
        return;
    }

    const double Now = FPlatformTime::Seconds();
    const double StartTimeout = bNeonCombat ? 16.0 : StartupWaitSeconds;
    const double LossGrace = bNeonCombat ? 2.50 : TrackingLossGraceSeconds;
    IXRTrackingSystem* XR = GEngine ? GEngine->XRSystem.Get() : nullptr;
    const bool bStereo = IsStereoEnabled();
    FQuat Orientation = FQuat::Identity;
    FVector Position = FVector::ZeroVector;
    const int32 Focus = FApp::UseVRFocus() ? (FApp::HasVRFocus() ? 1 : 0) : -1;
    if (bNeonCombat && Focus != LastFocus)
    {
        LastFocus = Focus;
        LogState(TEXT("focus"), *FString::Printf(TEXT("vr_focus=%d"), Focus));
    }
    const bool bHeadTracked = XR && XR->GetSystemName() == FName(TEXT("OpenXR")) && bStereo
        && XR->IsHeadTrackingAllowedForWorld(*GetWorld()) && XR->IsTracking(IXRTrackingSystem::HMDDeviceId)
        && XR->GetCurrentPose(IXRTrackingSystem::HMDDeviceId, Orientation, Position)
        && !Orientation.ContainsNaN() && Orientation.IsNormalized() && !Position.ContainsNaN();

    auto* Character = CastChecked<ACharacter>(GetOwner());
    const auto* Movement = Character->GetCharacterMovement();
    const bool bStanding = Movement && Movement->IsMovingOnGround() && Movement->CurrentFloor.IsWalkableFloor();
    const TCHAR* FloorOrigin = bHeadTracked && bRequestedFloorOrigin ? FloorOriginName(XR->GetTrackingOrigin()) : nullptr;
    if (State == EState::Waiting && Now - StateStartedAt >= StartTimeout)
    {
        const TCHAR* Reason = !bHeadTracked ? TEXT("tracked_openxr_session_unavailable")
            : !FloorOrigin ? TEXT("floor_origin_unavailable") : TEXT("player_not_grounded");
        ReturnToDesktop(Reason);
        return;
    }
    if (State == EState::Waiting && bHeadTracked && !bRequestedFloorOrigin)
    {
        XR->SetTrackingOrigin(EHMDTrackingOrigin::LocalFloor);
        bRequestedFloorOrigin = true;
        // OpenXR refreshes its tracking space on the next frame.
        return;
    }

    if (FloorOrigin && (State != EState::Waiting || bStanding)
        && (State != EState::Lost || Now - StateStartedAt < LossGrace))
    {
        if (!IsActive())
        {
            State = EState::Active;
            StateStartedAt = Now;
            CombatGuideUntil = Now + 20.;
            HeadCamera->Activate();
            Status = TEXT("OpenXR headset tracked | waiting for grips");
            UpdateControlGuide();
            LogState(TEXT("active"), *FString::Printf(TEXT("system=OpenXR origin=%s stereo=1"), FloorOrigin));
        }
        if (bNeonCombat)
        {
            CombatHeadLocal = Position;
            CombatOrientationLocal = Orientation;
            UpdateCombatFloor(*Character, Position);
            if (Now > CombatGuideUntil && bLeftTracked && bRightTracked && !ControlGuide->bHiddenInGame)
            {
                UpdateControlGuide();
            }
        }
        else
        {
            const FVector FloorOffset(0.0, 0.0, -Character->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight());
            if (TrackingOrigin->GetRelativeLocation() != FloorOffset)
            {
                TrackingOrigin->SetRelativeLocation(FloorOffset);
            }
        }
        UpdateHands();
        return;
    }

    if (IsActive())
    {
        State = EState::Lost;
        if (CombatReadout) { CombatReadout->SetHiddenInGame(true, true); }
        StateStartedAt = Now;
        Status = TEXT("OpenXR tracking lost | standing controls paused");
        UpdateControlGuide();
        LogState(TEXT("lost"), TEXT("reason=tracking_interrupted"));
        UpdateHands();
    }
    if (State == EState::Lost && (!bStereo || Now - StateStartedAt >= LossGrace))
    {
        ReturnToDesktop(TEXT("tracking_interrupted"));
    }
}

void URiverlightTrackedXR::UpdateHands()
{
    const bool bLeftNow = IsActive() && HasFullTracking(LeftGrip);
    const bool bRightNow = IsActive() && HasFullTracking(RightGrip);
    if (bLeftNow == bLeftTracked && bRightNow == bRightTracked)
    {
        return;
    }
    bLeftTracked = bLeftNow;
    bRightTracked = bRightNow;
    if (bNeonCombat && bLeftTracked && bRightTracked) { CombatGuideUntil = FPlatformTime::Seconds() + 12.; }
    if (LeftVisual) { LeftVisual->SetHiddenInGame(!bLeftTracked, true); }
    if (RightVisual) { RightVisual->SetHiddenInGame(!bRightTracked, true); }
    if (IsActive())
    {
        Status = bLeftTracked && bRightTracked ? TEXT("OpenXR headset and both grips tracked")
            : bLeftTracked ? TEXT("OpenXR headset and left grip tracked")
            : bRightTracked ? TEXT("OpenXR headset and right grip tracked")
            : TEXT("OpenXR headset tracked | waiting for grips");
    }
    UpdateControlGuide();
    LogState(TEXT("hands"), *FString::Printf(TEXT("left=%d right=%d"), bLeftTracked, bRightTracked));
}

void URiverlightTrackedXR::UpdateControlGuide()
{
    const bool bVisible = ShouldHoldStandingInput()
        || (IsActive() && (!bNeonCombat || FPlatformTime::Seconds() <= CombatGuideUntil || !bLeftTracked || !bRightTracked));
    ControlGuide->SetHiddenInGame(!bVisible, true);
    if (bVisible)
    {
        const bool bReady = IsActive() && bLeftTracked && bRightTracked;
        ControlGuide->SetTextRenderColor(bReady ? FColor(175, 255, 230) : FColor(255, 204, 124));
        ControlGuide->SetText(FText::FromString(ShouldHoldStandingInput()
            ? TEXT("Tracking paused")
            : bReady ? (bNeonCombat ? TEXT("LEFT STICK   Move      RIGHT STICK   Turn\nA   Flight      B   Reset      X   Guard\nLeft stick click   Jump\nMilky Way   ESO/S. Brunier  |  CC BY 4.0")
                : TEXT("A or right stick click: step   B: reset   X: guard"))
                : !bLeftTracked && !bRightTracked ? TEXT("Wake both controllers and hold them in view")
                : bLeftTracked ? TEXT("Bring the right controller into view")
                : TEXT("Bring the left controller into view")));
        FitXRPlate(*ControlGuide, GuidePlate);
    }
}

void URiverlightTrackedXR::ReturnToDesktop(const TCHAR* Reason)
{
    if (!RequestMonoView())
    {
        return;
    }
    State = EState::Unavailable;
    Status = TEXT("OpenXR unavailable | desktop view");
    bHasTrackedView = false;
    UpdateControlGuide();
    if (CombatReadout) { CombatReadout->SetHiddenInGame(true, true); }
    HeadCamera->Deactivate();
    LeftGrip->SetComponentTickEnabled(false);
    RightGrip->SetComponentTickEnabled(false);
    SetComponentTickEnabled(false);
    LogState(TEXT("fallback"), *FString::Printf(TEXT("reason=%s stereo=0"), Reason));
}

void URiverlightTrackedXR::LogState(const TCHAR* Event, const TCHAR* Details) const
{
    const TCHAR* StateName = State == EState::Waiting ? TEXT("waiting") : State == EState::Active ? TEXT("active")
        : State == EState::Lost ? TEXT("lost") : TEXT("unavailable");
    UE_LOG(LogRiverlightTrackedXR, Display, TEXT("[RiverlightTrackedXR] event=%s state=%s pawn_id=%u %s"),
        Event, StateName, GetOwner()->GetUniqueID(), Details);
}

void URiverlightTrackedXR::Shutdown()
{
    if (!TrackingOrigin)
    {
        return;
    }
    if (State != EState::Unavailable)
    {
        RequestMonoView();
    }
    State = EState::Unavailable;
    Status = TEXT("OpenXR unavailable | desktop view");
    bHasTrackedView = bRequestedFloorOrigin = bLeftTracked = bRightTracked = false;
    SetComponentTickEnabled(false);
    if (LeftGrip) { RemoveTickPrerequisiteComponent(LeftGrip); }
    if (RightGrip) { RemoveTickPrerequisiteComponent(RightGrip); }
    for (auto& Trim : CombatHandTrim) { DestroyPart(Trim); }
    CombatHandTrim.Reset();
    DestroyPart(LeftVisual);
    DestroyPart(RightVisual);
    DestroyPart(LeftGrip);
    DestroyPart(RightGrip);
    DestroyPart(GuidePlate);
    DestroyPart(ReadoutPlate);
    CombatReadoutText.Reset();
    LastFocus = -2;
    DestroyPart(ControlGuide);
    DestroyPart(CombatReadout);
    DestroyPart(HeadCamera);
    DestroyPart(TrackingOrigin);
}

void URiverlightTrackedXR::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    Shutdown();
    Super::EndPlay(EndPlayReason);
}
