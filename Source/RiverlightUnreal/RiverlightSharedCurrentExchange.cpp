#include "RiverlightSharedCurrentExchange.h"

#include "Components/InputComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/NetDriver.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerState.h"
#include "InputCoreTypes.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Net/UnrealNetwork.h"
#include "RiverlightGameMode.h"
#include "RiverlightLocalHarbor.h"
#include "RiverlightNeonBattleCity.h"
#include "RiverlightSharedEarthTravel.h"
#include "TimerManager.h"
#include "UObject/UObjectGlobals.h"

DEFINE_LOG_CATEGORY_STATIC(LogRiverlightSharedExchange, Log, All);

namespace
{
    constexpr double ReadyWindow = 4.0;
    constexpr double MinimumReadyInterval = .20;
    constexpr double PlateHalfWidth = 54.0;
    constexpr double PlateHeight = 4.0;
    const FVector PlatePositions[] = {{-1200, -110, 0}, {-900, 210, 0}, {-900, -110, 0}, {-1200, 210, 0}};
    const FVector SeatStarts[] = {{-330, -12, 112}, {-330, 132, 112}, {-185, -12, 112}, {-185, 132, 112}};
    const FLinearColor PlateColors[] = {
        {.05f, .72f, 1.1f}, {1.24f, .55f, .06f}, {.71f, .34f, 1.32f}, {.11f, 1.05f, .44f}
    };
    constexpr int32 MaxSeats = UE_ARRAY_COUNT(PlatePositions);
    static_assert(UE_ARRAY_COUNT(PlateColors) == MaxSeats && UE_ARRAY_COUNT(SeatStarts) == MaxSeats);

    const TCHAR* const PadSymbols[MaxSeats] = { TEXT("1"), TEXT("2"), TEXT("3"), TEXT("4") };

    bool IsSeat(int32 Seat)
    {
        return Seat >= 0 && Seat < MaxSeats;
    }

    uint8 SeatBit(int32 Seat)
    {
        return static_cast<uint8>(1 << Seat);
    }

    const TCHAR* SeatName(int32 Seat)
    {
        static const TCHAR* Names[] = {TEXT("Jade"), TEXT("Amber"), TEXT("Violet"), TEXT("Fern")};
        return Names[Seat];
    }

    bool HasTeam(uint8 Mask)
    {
        // The listen host must be present, plus at least one guest.
        return (Mask & 1) && Mask != 1;
    }

    bool ParseEndpoint(FString& Endpoint)
    {
        FString Host, Port;
        if (!Endpoint.Split(TEXT(":"), &Host, &Port))
        {
            Host = Endpoint;
            Port = TEXT("7777");
        }
        if (Host.IsEmpty() || Host.Len() > 253 || Port.IsEmpty() || Port.Len() > 5)
        {
            return false;
        }
        for (TCHAR C : Host)
        {
            if (!(FChar::IsAlnum(C) || C == '.' || C == '-')) { return false; }
        }
        for (TCHAR C : Port)
        {
            if (!FChar::IsDigit(C)) { return false; }
        }
        if (Host.StartsWith(TEXT(".")) || Host.EndsWith(TEXT(".")) || Host.Contains(TEXT(".."))
            || !FMath::IsWithinInclusive(FCString::Atoi(*Port), 1, 65535))
        {
            return false;
        }
        Endpoint = Host + TEXT(":") + Port;
        return true;
    }
}

void URiverlightExchangeTravel::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    bHost = FParse::Param(FCommandLine::Get(), TEXT("RiverlightHost"));
    const bool bJoin = FParse::Value(FCommandLine::Get(), TEXT("RiverlightJoin="), Endpoint);
    if (!bHost && !bJoin) { return; }
    if ((bHost && bJoin) || (bJoin && !ParseEndpoint(Endpoint)))
    {
        UE_LOG(LogRiverlightSharedExchange, Warning, TEXT("Choose one of -RiverlightHost or -RiverlightJoin=host:port."));
        return;
    }
    FCoreUObjectDelegates::PostLoadMapWithWorld.AddUObject(this, &ThisClass::OnLoaded);
}

void URiverlightExchangeTravel::Deinitialize()
{
    FCoreUObjectDelegates::PostLoadMapWithWorld.RemoveAll(this);
    Super::Deinitialize();
}

void URiverlightExchangeTravel::OnLoaded(UWorld* World)
{
    if (!World || World->GetGameInstance() != GetGameInstance() || World->WorldType != EWorldType::Game)
    {
        return;
    }
    FCoreUObjectDelegates::PostLoadMapWithWorld.RemoveAll(this);
    if (World->GetNetMode() == NM_Standalone)
    {
        World->GetTimerManager().SetTimerForNextTick(this, &ThisClass::StartTravel);
    }
}

void URiverlightExchangeTravel::StartTravel()
{
    auto* Player = GetGameInstance()->GetFirstLocalPlayerController();
    if (!Player || Player->GetNetMode() != NM_Standalone) { return; }
    if (bHost)
    {
        UGameplayStatics::OpenLevel(Player, FName(TEXT("/Game/Maps/SkyCourt")), true,
            TEXT("game=/Script/RiverlightUnreal.RiverlightSharedCurrentExchangeMode?listen?RiverlightNetwork=1"));
    }
    else
    {
        Player->ClientTravel(Endpoint, TRAVEL_Absolute);
    }
}

void ARiverlightSharedCurrentExchangeState::GetLifetimeReplicatedProps(
    TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(ARiverlightSharedCurrentExchangeState, Capacity);
    DOREPLIFETIME(ARiverlightSharedCurrentExchangeState, Session);
    DOREPLIFETIME(ARiverlightSharedCurrentExchangeState, Drill);
}

void ARiverlightSharedCurrentExchangeState::BeginPlay()
{
    Super::BeginPlay();
    OnRep_Session();
}

bool ARiverlightSharedCurrentExchangeState::OpenOnServer(int32 SeatCount)
{
    if (GetNetMode() != NM_ListenServer || !HasAuthority() || (SeatCount != 2 && SeatCount != MaxSeats))
    {
        return false;
    }
    Capacity = static_cast<uint8>(SeatCount);
    if (!BuildLocalCity()) { return false; }
    Session = FGuid::NewGuid();
    ForceNetUpdate();
    return true;
}

void ARiverlightSharedCurrentExchangeState::OnRep_Session()
{
    if (GetNetMode() == NM_Client && Session.IsValid() && (Capacity == 2 || Capacity == MaxSeats)
        && !bLocalCityReady && BuildLocalCity())
    {
        UE_LOG(LogRiverlightSharedExchange, Display, TEXT("event=scene_built role=client session=%s"),
            *Session.ToString(EGuidFormats::Digits));
    }
}

bool ARiverlightSharedCurrentExchangeState::BuildLocalCity()
{
    if (bLocalCityReady)
    {
        return true;
    }
    auto* World = GetWorld();
    if (!World || !World->GetMapName().EndsWith(TEXT("SkyCourt")))
    {
        return false;
    }

    auto* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
    auto* Emitter = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Riverlight/Art/Cyberspace/M_SectorEmitter.M_SectorEmitter"));
    if (!Cube || !Emitter)
    {
        return false;
    }

    FActorSpawnParameters Spawn;
    Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    LocalCity = World->SpawnActor<ARiverlightNeonBattleCity>(FVector::ZeroVector, FRotator::ZeroRotator, Spawn);
    if (!IsValid(LocalCity.Get()))
    {
        return false;
    }
    LocalCity->BuildCity(true);
    if (!LocalCity->IsCityBuilt())
    {
        LocalCity->Destroy();
        LocalCity = nullptr;
        return false;
    }

    double Tops[MaxSeats];
    for (int32 Index = 0; Index < Capacity; ++Index)
    {
        Tops[Index] = LocalCity->GetCurrentExchangeSupportZ(PlatePositions[Index]);
        if (Tops[Index] < 30.0 || Tops[Index] > 40.0)
        {
            LocalCity->Destroy();
            LocalCity = nullptr;
            UE_LOG(LogRiverlightSharedExchange, Error, TEXT("event=scene_rejected reason=missing_dojo_floor seat=%d"), Index);
            return false;
        }
    }
    for (int32 Index = 0; Index < Capacity; ++Index)
    {
        auto* Plate = NewObject<UStaticMeshComponent>(LocalCity.Get());
        LocalCity->AddInstanceComponent(Plate);
        Plate->SetupAttachment(LocalCity->GetRootComponent());
        Plate->SetMobility(EComponentMobility::Static);
        Plate->SetStaticMesh(Cube);
        Plate->SetRelativeLocation(PlatePositions[Index] + FVector(0, 0, Tops[Index] + PlateHeight * .5));
        Plate->SetRelativeScale3D(FVector(PlateHalfWidth * .02, PlateHalfWidth * .02, PlateHeight * .01));
        Plate->SetCollisionProfileName(TEXT("BlockAll"));
        Plate->SetGenerateOverlapEvents(false);
        Plate->SetCanEverAffectNavigation(false);
        Plate->SetCastShadow(false);
        auto* Material = UMaterialInstanceDynamic::Create(Emitter, Plate);
        Plate->SetMaterial(0, Material);
        Plate->RegisterComponent();
        Plates.Add(Plate);
        PlateMaterials.Add(Material);
    }
    bLocalCityReady = true;
    OnRep_Drill();
    return true;
}

const UStaticMeshComponent* ARiverlightSharedCurrentExchangeState::GetLocalPlate(int32 Seat) const
{
    return Plates.IsValidIndex(Seat) ? Plates[Seat].Get() : nullptr;
}

void ARiverlightSharedCurrentExchangeState::PublishDrill(const FRiverlightExchangeDrillView& View)
{
    if (!HasAuthority() || GetNetMode() != NM_ListenServer
        || (Drill.Connected == View.Connected && Drill.OnPlates == View.OnPlates && Drill.Ready == View.Ready
            && Drill.Completed == View.Completed && Drill.ReadyUntil == View.ReadyUntil
            && Drill.bStepOffToReset == View.bStepOffToReset))
    {
        return;
    }
    Drill = View;
    OnRep_Drill();
    ForceNetUpdate();
}

void ARiverlightSharedCurrentExchangeState::OnRep_Drill()
{
    for (int32 Index = 0; Index < PlateMaterials.Num(); ++Index)
    {
        if (auto* Material = PlateMaterials[Index].Get())
        {
            const uint8 Bit = SeatBit(Index);
            const float Gain = Drill.bStepOffToReset ? 1.8f : (Drill.Ready & Bit) ? 2.5f
                : (Drill.OnPlates & Bit) ? 1.4f : .65f;
            Material->SetVectorParameterValue(TEXT("Color"), PlateColors[Index] * Gain);
        }
    }
}

void ARiverlightSharedCurrentExchangeController::AssignExchangeSeat(int32 NewSeat)
{
    if (HasAuthority())
    {
        Seat = NewSeat;
        ForceNetUpdate();
    }
}

void ARiverlightSharedCurrentExchangeController::GetLifetimeReplicatedProps(
    TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME_CONDITION(ARiverlightSharedCurrentExchangeController, Seat, COND_OwnerOnly);
}

void ARiverlightSharedCurrentExchangeController::SetupInputComponent()
{
    Super::SetupInputComponent();
    InputComponent->BindAxis(TEXT("Forward"), this, &ThisClass::MoveForward);
    InputComponent->BindAxis(TEXT("Right"), this, &ThisClass::MoveRight);
    InputComponent->BindAxis(TEXT("MouseX"), this, &ThisClass::LookRight);
    InputComponent->BindAxis(TEXT("MouseY"), this, &ThisClass::LookUp);
    InputComponent->BindAxis(TEXT("LookX"), this, &ThisClass::GamepadLookRight);
    InputComponent->BindAxis(TEXT("LookY"), this, &ThisClass::GamepadLookUp);
    InputComponent->BindAction(TEXT("Jump"), IE_Pressed, this, &ThisClass::StartJump);
    InputComponent->BindAction(TEXT("Jump"), IE_Released, this, &ThisClass::FinishJump);
    InputComponent->BindAction(TEXT("TravelBetweenMaps"), IE_Pressed, this, &ThisClass::ReadyOnPlate);
    InputComponent->BindKey(EKeys::Gamepad_FaceButton_Left, IE_Pressed, this, &ThisClass::ReadyOnPlate);
    InputComponent->BindKey(EKeys::F10, IE_Pressed, this, &ThisClass::ReturnToSolo);
}

void ARiverlightSharedCurrentExchangeController::ReturnToSolo()
{
    if (IsLocalController())
    {
        UGameplayStatics::OpenLevel(this, FName(TEXT("/Game/Maps/SkyCourt")), true, TEXT("NeonBattle=1"));
    }
}

void ARiverlightSharedCurrentExchangeController::MoveForward(float Value)
{
    if (auto* ControlledPawn = GetPawn().Get(); ControlledPawn && Value != 0.f)
    {
        ControlledPawn->AddMovementInput(FRotator(0, GetControlRotation().Yaw, 0).Vector(), Value);
    }
}

void ARiverlightSharedCurrentExchangeController::MoveRight(float Value)
{
    if (auto* ControlledPawn = GetPawn().Get(); ControlledPawn && Value != 0.f)
    {
        ControlledPawn->AddMovementInput(FRotator(0, GetControlRotation().Yaw + 90.0, 0).Vector(), Value);
    }
}

void ARiverlightSharedCurrentExchangeController::LookRight(float Value) { AddYawInput(Value); }
void ARiverlightSharedCurrentExchangeController::LookUp(float Value) { AddPitchInput(-Value); }

void ARiverlightSharedCurrentExchangeController::GamepadLookRight(float Value)
{
    AddYawInput(Value * GetWorld()->GetDeltaSeconds() * 116.f);
}

void ARiverlightSharedCurrentExchangeController::GamepadLookUp(float Value)
{
    AddPitchInput(-Value * GetWorld()->GetDeltaSeconds() * 86.f);
}

void ARiverlightSharedCurrentExchangeController::StartJump()
{
    if (auto* ControlledCharacter = GetCharacter()) { ControlledCharacter->Jump(); }
}

void ARiverlightSharedCurrentExchangeController::FinishJump()
{
    if (auto* ControlledCharacter = GetCharacter()) { ControlledCharacter->StopJumping(); }
}

void ARiverlightSharedCurrentExchangeController::ReadyOnPlate()
{
    const auto* State = GetWorld()->GetGameState<ARiverlightSharedCurrentExchangeState>();
    if (IsLocalController() && GetPawn() && State && State->HasLocalCity() && State->GetSession().IsValid())
    {
        ServerExchangeReady(State->GetSession());
    }
}

void ARiverlightSharedCurrentExchangeController::PlayerTick(float DeltaSeconds)
{
    Super::PlayerTick(DeltaSeconds);
    if (!IsLocalController() || HasAuthority() || GetPawn() || Seat <= 0 || !IsSeat(Seat))
    {
        return;
    }

    const auto* State = GetWorld()->GetGameState<ARiverlightSharedCurrentExchangeState>();
    const double Now = GetWorld()->GetTimeSeconds();
    if (State && State->HasLocalCity() && State->GetSession().IsValid() && Now >= NextSceneReadyRequest)
    {
        NextSceneReadyRequest = Now + 1.0;
        ServerExchangeSceneReady(State->GetSession());
    }
}

void ARiverlightSharedCurrentExchangeController::ServerExchangeSceneReady_Implementation(FGuid Session)
{
    if (auto* Mode = GetWorld()->GetAuthGameMode<ARiverlightSharedCurrentExchangeMode>())
    {
        Mode->AcceptSceneReady(*this, Session);
    }
}

void ARiverlightSharedCurrentExchangeController::ServerExchangeReady_Implementation(FGuid Session)
{
    if (auto* Mode = GetWorld()->GetAuthGameMode<ARiverlightSharedCurrentExchangeMode>())
    {
        Mode->AcceptReady(*this, Session);
    }
}

void ARiverlightSharedCurrentExchangeHUD::DrawHUD()
{
    Super::DrawHUD();
    const auto* Player = Cast<ARiverlightSharedCurrentExchangeController>(GetOwningPlayerController());
    const auto* State = GetWorld()->GetGameState<ARiverlightSharedCurrentExchangeState>();
    if (!Canvas || !Player || !State || !GEngine)
    {
        return;
    }
    const auto& View = State->GetDrill();
    const int32 Seat = Player->GetExchangeSeat();
    const bool bHasSeat = IsSeat(Seat);
    const uint8 Own = bHasSeat ? SeatBit(Seat) : 0;
    const FString SeatLine = bHasSeat ? FString::Printf(TEXT("Your plate: %s"), SeatName(Seat)) : TEXT("Waiting for a seat");
    const FString Step = !State->HasLocalCity() ? TEXT("Preparing Current Exchange")
        : View.bStepOffToReset ? TEXT("Everyone step off the plates to reset")
        : !HasTeam(View.Connected) ? TEXT("Waiting for another explorer")
        : !(View.OnPlates & Own) ? TEXT("Walk west through the gate to your marked plate")
        : View.Ready & Own ? FString::Printf(TEXT("Hold position   %.1f s left"),
            FMath::Max(0.0, View.ReadyUntil - State->GetServerWorldTimeSeconds()))
        : TEXT("While grounded on your plate, press F / X / Square");
    const float Scale = FMath::Clamp(Canvas->SizeY / 900.f, .6f, 1.35f);
    const float Width = FMath::Min(565.f * Scale, Canvas->SizeX - 32.f);
    UFont* Font = GEngine->GetMediumFont();
    if (!Font || Width < 100.f)
    {
        return;
    }
    const FLinearColor Caption(.83f, .92f, .96f);
    DrawRect(FLinearColor(.02f, .04f, .075f, .92f), 16, 16, Width, 128.f * Scale);
    DrawText(TEXT("CURRENT EXCHANGE"), Caption, 28, 23, Font, 1.18f * Scale);
    const int32 Count = static_cast<int32>(FMath::CountBits(static_cast<uint32>(View.Connected)));
    DrawText(FString::Printf(TEXT("Team drill   %d / %d    |    F10  %s"), Count, State->GetCapacity(),
        Seat == 0 ? TEXT("End session") : TEXT("Leave")), Caption, 28, 50, Font, .91f * Scale);
    const FLinearColor GrayscaleText(1.0f, 1.0f, 1.0f);
    const FString SeatSymbol = bHasSeat ? PadSymbols[Seat] : TEXT("");
    DrawText(SeatLine + FString::Printf(TEXT(" %s    |    Shared rounds %d"), *SeatSymbol, View.Completed),
        bHasSeat ? GrayscaleText : Caption, 28, 76, Font, .91f * Scale);
    DrawText(Step, Caption, 28, 102, Font, .86f * Scale);
    if (const auto* Plate = State->GetLocalPlate(Seat); Plate && !(View.OnPlates & Own))
    {
        FVector2D Screen;
        if (Player->ProjectWorldLocationToScreen(Plate->GetComponentLocation() + FVector(0, 0, 65), Screen, true)
            && Screen.Y > 16.f + 128.f * Scale)
        {
            const FString PlateSymbol = bHasSeat ? PadSymbols[Seat] : TEXT("");
            DrawText(PlateSymbol, GrayscaleText, Screen.X, Screen.Y, Font, Scale);
        }
    }
}

ARiverlightSharedCurrentExchangeMode::ARiverlightSharedCurrentExchangeMode()
{
    DefaultPawnClass = ARiverlightSurveyor::StaticClass();
    PlayerControllerClass = ARiverlightSharedCurrentExchangeController::StaticClass();
    GameStateClass = ARiverlightSharedCurrentExchangeState::StaticClass();
    HUDClass = ARiverlightSharedCurrentExchangeHUD::StaticClass();
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.TickInterval = .08f;
}

void ARiverlightSharedCurrentExchangeMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
    Super::InitGame(MapName, Options, ErrorMessage);
    UNetDriver* Driver = GetWorld()->GetNetDriver();
    const bool bLocalHarbor = Cast<URiverlightHarborNetDriver>(Driver) != nullptr;
    bNetworkSession = Driver && !bLocalHarbor && Driver->NetDriverName == NAME_GameNetDriver
        && FParse::Param(FCommandLine::Get(), TEXT("RiverlightHost"))
        && UGameplayStatics::ParseOption(Options, TEXT("RiverlightNetwork")) == TEXT("1");
    Capacity = bNetworkSession ? MaxSeats : 2;
    bAuthorizedRoute = ErrorMessage.IsEmpty() && MapName.EndsWith(TEXT("SkyCourt"))
        && GetWorld()->WorldType == EWorldType::Game && GetNetMode() == NM_ListenServer
        && (bLocalHarbor || bNetworkSession);
    if (!bAuthorizedRoute && ErrorMessage.IsEmpty())
    {
        ErrorMessage = TEXT("Start Current Exchange with -RiverlightHost or the local training launcher.");
    }
}

void ARiverlightSharedCurrentExchangeMode::InitGameState()
{
    Super::InitGameState();
    auto* State = GetGameState<ARiverlightSharedCurrentExchangeState>();
    if (bAuthorizedRoute && (!State || !State->OpenOnServer(Capacity)))
    {
        bAuthorizedRoute = false;
        UE_LOG(LogRiverlightSharedExchange, Error, TEXT("event=scene_rejected role=server"));
    }
}

void ARiverlightSharedCurrentExchangeMode::PreLogin(const FString& Options, const FString& Address,
    const FUniqueNetIdRepl& UniqueId, FString& ErrorMessage)
{
    Super::PreLogin(Options, Address, UniqueId, ErrorMessage);
    if (ErrorMessage.IsEmpty() && (!bAuthorizedRoute || (!bNetworkSession && !RiverlightSharedEarthTravel::IsLoopback(Address))
        || FindGuestSeat() == INDEX_NONE))
    {
        ErrorMessage = TEXT("This Current Exchange session is unavailable or full.");
    }
}

int32 ARiverlightSharedCurrentExchangeMode::FindGuestSeat() const
{
    for (int32 Seat = 1; Seat < Capacity; ++Seat)
    {
        if (!Seats[Seat].Controller.IsValid()) { return Seat; }
    }
    return INDEX_NONE;
}

FString ARiverlightSharedCurrentExchangeMode::InitNewPlayer(APlayerController* NewPlayer, const FUniqueNetIdRepl& UniqueId,
    const FString& Options, const FString& Portal)
{
    auto* Controller = Cast<ARiverlightSharedCurrentExchangeController>(NewPlayer);
    if (!bAuthorizedRoute || !Controller)
    {
        return TEXT("Shared Current Exchange is unavailable.");
    }
    const auto* State = GetGameState<ARiverlightSharedCurrentExchangeState>();
    if (!State || !State->HasLocalCity() || !State->GetSession().IsValid())
    {
        return TEXT("Current Exchange geometry is not ready.");
    }
    const int32 Seat = Controller->IsLocalController() ? 0 : FindGuestSeat();
    if (!IsSeat(Seat) || Seats[Seat].Controller.IsValid())
    {
        return TEXT("The requested seat is occupied.");
    }
    const FString Error = Super::InitNewPlayer(NewPlayer, UniqueId, Options, Portal);
    if (!Error.IsEmpty())
    {
        return Error;
    }

    Seats[Seat] = {};
    Seats[Seat].Controller = Controller;
    Seats[Seat].bGeometryReady = Seat == 0;
    Controller->AssignExchangeSeat(Seat);
    if (auto* Identity = Controller->GetPlayerState<APlayerState>())
    {
        Identity->SetPlayerName(SeatName(Seat));
    }
    RefreshDrill(GetWorld()->GetTimeSeconds());
    UE_LOG(LogRiverlightSharedExchange, Display, TEXT("event=seat_assigned seat=%d local=%d session=%s"),
        Seat, Seat == 0, *State->GetSession().ToString(EGuidFormats::Digits));
    return {};
}

int32 ARiverlightSharedCurrentExchangeMode::FindSeat(const AController* Player) const
{
    for (int32 Seat = 0; Player && Seat < Capacity; ++Seat)
    {
        if (Seats[Seat].Controller.Get() == Player)
        {
            return Seat;
        }
    }
    return INDEX_NONE;
}

void ARiverlightSharedCurrentExchangeMode::RestartPlayer(AController* NewPlayer)
{
    const int32 Seat = FindSeat(NewPlayer);
    if (!bAuthorizedRoute || !IsSeat(Seat) || !Seats[Seat].bGeometryReady || NewPlayer->GetPawn())
    {
        return;
    }
    RestartPlayerAtTransform(NewPlayer, FTransform(FRotator(0, 180, 0), SeatStarts[Seat]));
    if (auto* Pawn = Cast<ARiverlightSurveyor>(NewPlayer->GetPawn()))
    {
        // The wardrobe has two base palettes and up to four jacket/trim styles.
        constexpr uint8 Styles[] = {0, 0, 11, 14};
        Pawn->SetSharedOutfit(Seat % 2, Styles[Seat]);
        UE_LOG(LogRiverlightSharedExchange, Display, TEXT("event=possessed seat=%d pawn=%s"),
            Seat, *Pawn->GetName());
    }
}

void ARiverlightSharedCurrentExchangeMode::AcceptSceneReady(ARiverlightSharedCurrentExchangeController& Player,
    const FGuid& Session)
{
    const auto* State = GetGameState<ARiverlightSharedCurrentExchangeState>();
    const int32 Seat = FindSeat(&Player);
    if (!bAuthorizedRoute || !State || Session != State->GetSession() || Seat <= 0
        || !Player.GetNetConnection() || !Player.HasClientLoadedCurrentWorld() || Player.GetPawn())
    {
        return;
    }
    if (!Seats[Seat].bGeometryReady)
    {
        Seats[Seat].bGeometryReady = true;
        UE_LOG(LogRiverlightSharedExchange, Display, TEXT("event=scene_acknowledged seat=%d session=%s"),
            Seat, *Session.ToString(EGuidFormats::Digits));
    }
    RestartPlayer(&Player);
}

bool ARiverlightSharedCurrentExchangeMode::PawnOnPlate(int32 Seat) const
{
    const auto* State = GetGameState<ARiverlightSharedCurrentExchangeState>();
    const auto* Controller = Seats[Seat].Controller.Get();
    const auto* Pawn = Controller ? Cast<ARiverlightSurveyor>(Controller->GetPawn()) : nullptr;
    const auto* Movement = Pawn ? Pawn->GetCharacterMovement() : nullptr;
    const auto* Plate = State ? State->GetLocalPlate(Seat) : nullptr;
    if (!Pawn || Pawn->GetController() != Controller || !Pawn->HasAuthority() || !Plate || !Movement
        || !Movement->IsMovingOnGround() || !Movement->CurrentFloor.IsWalkableFloor()
        || Movement->CurrentFloor.HitResult.GetComponent() != Plate)
    {
        return false;
    }
    const FVector Offset = Pawn->GetActorLocation() - Plate->GetComponentLocation();
    return FMath::Abs(Offset.X) <= PlateHalfWidth - 10.0 && FMath::Abs(Offset.Y) <= PlateHalfWidth - 10.0;
}

void ARiverlightSharedCurrentExchangeMode::RefreshDrill(double Now)
{
    const uint8 PriorTeam = Drill.Connected;
    Drill.Connected = Drill.OnPlates = 0;
    for (int32 Seat = 0; Seat < Capacity; ++Seat)
    {
        auto& Entry = Seats[Seat];
        const auto* Controller = Entry.Controller.Get();
        const auto* Pawn = Controller ? Controller->GetCharacter() : nullptr;
        if (!Pawn || Pawn->GetController() != Controller || !Entry.bGeometryReady)
        {
            continue;
        }
        Drill.Connected |= SeatBit(Seat);
        if (!Entry.bReportedGrounded && Pawn->GetCharacterMovement()->IsMovingOnGround()
            && Pawn->GetCharacterMovement()->CurrentFloor.IsWalkableFloor())
        {
            Entry.bReportedGrounded = true;
            UE_LOG(LogRiverlightSharedExchange, Display, TEXT("event=grounded seat=%d pawn=%s"),
                Seat, *Pawn->GetName());
        }
        if (PawnOnPlate(Seat))
        {
            Drill.OnPlates |= SeatBit(Seat);
        }
    }
    if (Drill.Ready != 0 && (Now > Drill.ReadyUntil || Drill.Connected != PriorTeam || !HasTeam(Drill.Connected)
        || (Drill.OnPlates & Drill.Ready) != Drill.Ready))
    {
        Drill.Ready = 0;
        Drill.ReadyUntil = 0.0;
    }
    if (!HasTeam(Drill.Connected) || Drill.OnPlates == 0)
    {
        Drill.bStepOffToReset = false;
    }
    if (auto* State = GetGameState<ARiverlightSharedCurrentExchangeState>())
    {
        State->PublishDrill(Drill);
    }
}

void ARiverlightSharedCurrentExchangeMode::AcceptReady(ARiverlightSharedCurrentExchangeController& Player,
    const FGuid& Session)
{
    const auto* State = GetGameState<ARiverlightSharedCurrentExchangeState>();
    const int32 Seat = FindSeat(&Player);
    if (!bAuthorizedRoute || !State || Session != State->GetSession() || !IsSeat(Seat))
    {
        return;
    }
    const double Now = GetWorld()->GetTimeSeconds();
    auto& Entry = Seats[Seat];
    if (Now - Entry.LastReadyRequest < MinimumReadyInterval)
    {
        return;
    }
    Entry.LastReadyRequest = Now;
    RefreshDrill(Now);

    const uint8 Own = SeatBit(Seat);
    if (!HasTeam(Drill.Connected) || Drill.bStepOffToReset || !(Drill.OnPlates & Own) || (Drill.Ready & Own))
    {
        return;
    }
    if (Drill.Ready == 0)
    {
        Drill.ReadyUntil = Now + ReadyWindow;
    }
    Drill.Ready |= Own;
    UE_LOG(LogRiverlightSharedExchange, Display, TEXT("event=plate_ready seat=%d mask=%u"),
        Seat, static_cast<uint32>(Drill.Ready));
    if (Drill.Ready == Drill.Connected && Drill.OnPlates == Drill.Connected)
    {
        ++Drill.Completed;
        Drill.Ready = 0;
        Drill.ReadyUntil = 0.0;
        Drill.bStepOffToReset = true;
        UE_LOG(LogRiverlightSharedExchange, Display, TEXT("event=drill_complete count=%d session=%s"),
            Drill.Completed, *Session.ToString(EGuidFormats::Digits));
    }
    RefreshDrill(Now);
}

void ARiverlightSharedCurrentExchangeMode::Logout(AController* Exiting)
{
    const int32 Seat = FindSeat(Exiting);
    if (IsSeat(Seat))
    {
        Seats[Seat] = {};
        Drill.Ready = 0;
        Drill.ReadyUntil = 0.0;
        Drill.bStepOffToReset = false;
        UE_LOG(LogRiverlightSharedExchange, Display, TEXT("event=seat_released seat=%d"), Seat);
        RefreshDrill(GetWorld()->GetTimeSeconds());
    }
    Super::Logout(Exiting);
}

void ARiverlightSharedCurrentExchangeMode::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (bAuthorizedRoute)
    {
        RefreshDrill(GetWorld()->GetTimeSeconds());
    }
}
