#pragma once

#include "CoreMinimal.h"
#include "Camera/CameraTypes.h"
#include "Components/ActorComponent.h"
#include "RiverlightTrackedXR.generated.h"

class UCameraComponent;
class ACharacter;
class UMotionControllerComponent;
class USceneComponent;
class UStaticMeshComponent;
class UTextRenderComponent;

UCLASS()
class URiverlightTrackedXR : public UActorComponent
{
    GENERATED_BODY()

public:
    URiverlightTrackedXR();
    bool Initialize(bool bForNeonCombat = false);
    void Shutdown();
    bool IsActive() const;
    bool ShouldHoldStandingInput() const;
    bool TryGetCameraView(float DeltaTime, FMinimalViewInfo& OutView) const;
    bool TryGetTrackingOriginTransform(FTransform& OutTransform) const;
    bool TryGetHandTransform(bool bRight, FTransform& OutTransform) const;
    bool TryGetCombatHead(FTransform& OutTransform) const;
    void SnapCombatTurn(double Degrees);
    void RecenterCombatYaw();
    void UpdateCombatReadout(int32 Integrity, int32 Hostiles, bool bHoldingHostile, int32 RailCharge,
        int32 HostileImpactPercent, const TCHAR* DojoCue);
    const FString& GetStatus() const { return Status; }

    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction) override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
    enum class EState : uint8 { Waiting, Active, Lost, Unavailable };
    void UpdateHands();
    void UpdateControlGuide();
    void UpdateCombatFloor(ACharacter& Character, const FVector& HeadLocal);
    void ReturnToDesktop(const TCHAR* Reason);
    void LogState(const TCHAR* Event, const TCHAR* Details) const;

    UPROPERTY(Transient) TObjectPtr<USceneComponent> TrackingOrigin;
    UPROPERTY(Transient) TObjectPtr<UCameraComponent> HeadCamera;
    UPROPERTY(Transient) TObjectPtr<UTextRenderComponent> ControlGuide;
    UPROPERTY(Transient) TObjectPtr<UTextRenderComponent> CombatReadout;
    UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> GuidePlate;
    UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> ReadoutPlate;
    UPROPERTY(Transient) TObjectPtr<UMotionControllerComponent> LeftGrip;
    UPROPERTY(Transient) TObjectPtr<UMotionControllerComponent> RightGrip;
    UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> LeftVisual;
    UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> RightVisual;
    UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> CombatHandTrim;

    mutable FMinimalViewInfo LastTrackedView;
    mutable bool bHasTrackedView = false;
    FString Status = TEXT("OpenXR unavailable | desktop view");
    EState State = EState::Unavailable;
    double StateStartedAt = 0.0;
    bool bRequestedFloorOrigin = false;
    bool bLeftTracked = false;
    bool bRightTracked = false;
    bool bNeonCombat = false;
    double CombatGuideUntil = 0.;
    int32 LastFocus = -2;
    FVector CombatFloorOffset = FVector::ZeroVector;
    FVector CombatHeadLocal = FVector::ZeroVector;
    FQuat CombatOrientationLocal = FQuat::Identity;
    FString CombatReadoutText;
};
