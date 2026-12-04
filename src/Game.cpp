#include "ViewCull.h"
#include "Profile.h"
#include "Game.h"

#include "ChatFilter.h"
#include "City.h"
#include "Structures.h"
#include "VehicleModel.h"

#include "Account.h"
#include "Audio.h"
#include "Bear.h"
#include "BuildStamp.h"
#include "Online.h"
#include "GameLog.h"
#include "Platform.h"
#include "Input.h"
#include "Lang.h"

#include "CharacterModel.h"
#include "HorseModel.h"
#include "Hud.h"
#include "Humanoid.h"
#include "Hitbox.h"
#include "Rank.h"
#include "Minimap.h"
#include "UiFont.h"
#include "Shop.h"
#include "Layout.h"
#include "UiStyle.h"
#include "raylib.h"
#include "raymath.h"
#include "rlgl.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace
{
    const float kSoundLevels[4] = { 1.0f, 0.6f, 0.3f, 0.0f }; // ESC цэсний "Дуу" түвшнүүд

    // Компьютерийн видео карт, процессороор тохирох график (0 бага, 1 дунд, 2 өндөр). Тусдаа видео карт: өндөр,
    // хүчтэй суурилагдсан график: дунд, бусад (Intel UHD/HD г.м.): бага. 4-өөс цөөн цөмтэй процессор эсвэл хөтөч
    // (WebGL удаан): дундаас дээш биш. Хэт хүнд байвал WatchPerformance буцааж бууруулна.
    int RecommendedGraphics()
    {
        std::string gpu = GpuName();
        for (char& c : gpu) c = (char)std::tolower((unsigned char)c);
        auto has = [&](const char* word) { return gpu.find(word) != std::string::npos; };
        int tier = 0;
        if (has("geforce") || has("rtx") || has("gtx") || has("quadro") || has("radeon rx") || has("radeon pro") ||
            has("intel(r) arc") || has("intel arc") || has(" arc(tm)"))
        {
            tier = 2;
        }
        else if (has("iris xe") || has("iris(r) xe") || has("680m") || has("760m") || has("780m") || has("880m") ||
                 has("890m") || has("radeon(tm) graphics") || has("apple m"))
        {
            tier = 1;
        }
        if (has("swiftshader") || has("llvmpipe") || has("basic render") || has("microsoft basic")) tier = 0; // програмаар зурдаг
        const int cores = CpuCores();
        if (cores > 0 && cores <= 4) tier = std::min(tier, 1);
#if defined(__EMSCRIPTEN__)
        tier = std::min(tier, 1);
#endif
        TraceLog(LOG_INFO, "GAME: GPU \"%s\", %d CPU threads -> graphics %d", GpuName(), cores, tier);
        return tier;
    }
}

namespace
{
    const float kHeadshotDamage = 1.0e6f; // ямар ч зомбины амиас их
    const float kMountDistance = 2.2f;    // унааны ирмэгээс ийм зайд F дарж сууна
    const float kDoorDistance = 2.4f;     // хаалганы төвөөс ийм зайд F дарж нээж хаана
    const float kPassageDistance = 1.3f;  // шат, цонхны эхлэх цэгээс ийм зайд F дарж туулна
    // 1000 зомби устгах тутам зомбины хурд 1.5 дахин нэмэгдэнэ; тоглох боломжтой байхын тулд 3 дахинаар хязгаарлана.
    const int kKillsPerSpeedup = 1000;
    const float kDayLength = 480.0f; // бүтэн өдөр шөнө, секунд (≈5 мин өдөр, 2 мин шөнө)
    const float kZombieSpeedupStep = 1.5f;
    const float kMaxZombieSpeedMultiplier = 3.0f;
    // Даалгаврын доторх дэлгүүр: тоглолтын зоосоор (зомби алж олно), тоглолт дуусахад зоос, авсан юм алга болно.
    const int kRecruitCost = 300;         // нэг цэрэг элсүүлэх үнэ (энэ тоглолтод л)
    const int kGrenadeCost = 80;          // 4 гранат
    const int kHealCost = 100;            // багийн гурван гишүүний амийг 100% болгох
    const int kAmmoCost = 60;             // нөөц сум +kAmmoPack
    const int kAmmoPack = 500;
    const int kStartAmmo = 5000;          // тоглолт бүрийн эхний нөөц сум (багт нийтдээ)

    // Даалгаврын үеийн дэлгүүрийн бараа (цэсний дараалал = 1..7 товч).
    // (Байнгын сайжруулалт зөвхөн газрын зургийн дэлгүүрт Gold-оор.)
    enum class ShopOffer { Ammo, Grenades, Heal, Recruit, Count };

    // Цэсний мөрүүдийн байрлал: зурах ба товшилт шалгах хоёр үүнийг ашиглана.
    const float kShopPanelWidth = 620.0f, kShopRowHeight = 52.0f, kShopTop = 150.0f;
    Rectangle ShopRow(int index)
    {
        const float x = ((float)ViewWidth() - kShopPanelWidth) * 0.5f + 20.0f;
        return { x, kShopTop + (float)index * (kShopRowHeight + 6.0f), kShopPanelWidth - 40.0f, kShopRowHeight };
    }

    // Гарцын үйлдлийн нэр: [0] гарын заавар, [1] мэдрэгчтэй дэлгэцийн товчлуур.
    const char* PassageLabel(PassageKind kind, bool touch, bool rope = false)
    {
        if (rope && kind == PassageKind::LadderUp) return touch ? "ОЛСООР АВИРАХ" : "F — олсоор дээш авирах";
        if (rope && kind == PassageKind::LadderDown) return touch ? "ОЛСООР БУУХ" : "F — олсоор доош буух";
        switch (kind)
        {
        case PassageKind::LadderUp: return touch ? "ШАТААР АВИРАХ" : "F — шатаар авирах";
        case PassageKind::LadderDown: return touch ? "ШАТААР БУУХ" : "F — шатаар буух";
        case PassageKind::WindowOut: return touch ? "ЦОНХООР ГАРАХ" : "F — цонхоор гарах";
        case PassageKind::WindowIn: return touch ? "ЦОНХООР ОРОХ" : "F — цонхоор орох";
        case PassageKind::FenceOver: return touch ? "ХАШАА ДАВАХ" : "F — хашаа давах";
        default: return touch ? "ЦОНХНООС БУУХ" : "F — цонхноос зүүгдэж буух";
        }
    }
    const float kTeamVehicleRange = 70.0f; // багийн гишүүд ийм зайн доторх хэрэгслийг сонгож сууна
    const float kTeamBoardTime = 25.0f;    // ийм хугацаанд хүрч амжаагүй (гацсан) гишүүн шууд сууна

    // Хулганыг цонхонд түгжинэ (камерт). Мэдрэгчтэй дэлгэцэд заагч түгжигдэхгүй.
    void LockCursor()
    {
        if (!InTouchMode())
        {
            DisableCursor();
        }
    }
}

GameWindow::GameWindow(const GameConfig& config, const LaunchOptions& options)
{
    const bool benchmark = options.screenshotPath != nullptr;

    unsigned int flags = 0;
    if (config.msaa4x || options.forceMsaa) flags |= FLAG_MSAA_4X_HINT;
    if (config.vsync && !benchmark) flags |= FLAG_VSYNC_HINT;
    // Туршилтын цонх идэвхгүй нээгдэнэ: хэрэглэгчийн ажиллаж буй програмаас гарын оролтыг булаахгүй.
    // (--show: харагдах, идэвхтэй цонх — нуугдмал цонхны хэмжилттэй харьцуулахад)
    if (benchmark && !options.show) flags |= FLAG_WINDOW_UNFOCUSED;
    // Туршилт анхнаасаа нуугдмал цонхонд ажиллана (дэлгэцэнд гарч хэрэглэгчийн ажилд саад болохгүй).
    // Нуугдсан цонхны дэлгэцийн buffer найдваргүй тул зураглалыг дотоод зурагт хийж, дэлгэцийн зургийг тэндээс авна.
    const bool hidden = benchmark && !options.show;
    if (hidden) flags |= FLAG_WINDOW_HIDDEN;
    LangInit(-1); // бүсээр (ачааллын дэлгэцэнд); хадгалалт уншсаны дараа тоглогчийн сонголтоор
    SetConfigFlags(flags);

#if defined(__ANDROID__) || defined(ZM_IOS)
    InitWindow(0, 0, "Zombie Mongolia"); // утасны бүтэн дэлгэц
#if defined(ZM_IOS)
    IosUseWindowFramebuffer(GetWindowHandle()); // render texture-ийн дараа дэлгэц рүү (ViewInit-ээс өмнө)
#endif
    InSetTouchMode(true);
    ViewInit(720, true); // (4:3, 16:10 таблет: letterbox)
#else
    {
        // Туршилт: өөр дэлгэцийн хэмжээ (ZM_WINDOW=1600x720 — 20:9 утас ViewInit(720)-тэй ижил)
        int width = config.screenWidth, height = config.screenHeight;
        if (const char* size = benchmark ? std::getenv("ZM_WINDOW") : nullptr) std::sscanf(size, "%dx%d", &width, &height);
        InitWindow(width, height, "Zombie Mongolia");
    }
    // Цонхны икон (tools\make_icons.ps1 үүсгэнэ): exe-ийн хажуу эсвэл төслийн assets хавтсаас
    const std::string installed = std::string(GetApplicationDirectory()) + "assets/window_icon.png";
    for (const char* path : { "assets/window_icon.png", "../assets/window_icon.png", installed.c_str() })
    {
        if (!FileExists(path)) continue;
        Image icon = LoadImage(path);
        ImageFormat(&icon, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
        SetWindowIcon(icon);
        UnloadImage(icon);
        break;
    }
    InSetTouchMode(options.touch || WebIsTouchDevice()); // хөтөч: утас, таблет дээр мэдрэгчтэй товчлуурууд
    // (--touch туршилт: утас, таблетын адил letterbox, жишээ нь ZM_WINDOW=2752x2064 iPad)
    ViewInit(hidden && options.viewHeight <= 0 ? GetScreenHeight() : options.viewHeight, options.touch);
#endif
#if defined(__EMSCRIPTEN__)
    SetTargetFPS(0); // хөтөч: кадрын хурдыг requestAnimationFrame тогтооно (FrameYield)
#else
    SetTargetFPS(benchmark ? 0 : config.targetFps); // хэмжилтийн үед FPS-ийг хязгаарлахгүй
    if (const char* fps = benchmark ? std::getenv("ZM_FPS") : nullptr) SetTargetFPS(std::atoi(fps)); // туршилт: утас шиг бага FPS
#endif
    if (benchmark) TraceLog(LOG_INFO, "BENCH: window %s", hidden ? "hidden and unfocused" : "visible and focused (--show)");
    SetExitKey(KEY_NULL); // ESC-ийг өөрсдөө боловсруулна: эхлээд нээлттэй цонхыг хаана, дараа нь л гарна
    LoadUiFont();
    Splash::Begin(!benchmark); // туршилтын горимд эхлэлийн дэлгэцгүй

    // Ойрын хавтгайг холдуулснаар алсад гүний нарийвчлал сайжирна (зам, сүүдэр анивчихгүй).
    // Алсын хавтгай 12 км: хотын эргэн тойрны жинхэнэ уулс (World::FarLand) харагдана.
    rlSetClipPlanes(0.25, 12000.0);
}

GameWindow::~GameWindow()
{
    Audio::Shutdown();
    UnloadUiFont();
    ViewShutdown();
    CloseWindow();
}

Game::Game(const LaunchOptions& launchOptions)
    : options(launchOptions), window(config, options), world(config.worldHalfSize * kUlaanbaatarMapScale), player({ 0.0f, 0.0f, 0.0f }),
      camera(config)
{
    if (options.savePath)
    {
        SetSavePath(options.savePath); // туршилт: тусдаа хадгалалтын файл
    }
    if (options.relay)
    {
        // Туршилт: өөр relay сервер ("хост:порт"), эсвэл "off" — зөвхөн дотоод сүлжээ
        const std::string relay = options.relay;
        const size_t colon = relay.rfind(':');
        if (relay == "off") net.SetRelayServer("", 0);
        else if (colon == std::string::npos) net.SetRelayServer(relay, Net::kRelayTcpPort);
        else net.SetRelayServer(relay.substr(0, colon), (uint16_t)std::atoi(relay.c_str() + colon + 1));
    }
    SetCharacterBindPose(options.bindPose);
    Splash::Step(0.7f, "Дүрүүдийг ачаалж байна...");
    LoadCharacterModels(environment.CharacterShader()); // байхгүй бол дүрүүд кодоор үүсгэсэн дүрсээрээ зурагдана
    Splash::Step(0.84f, "Морьдыг ачаалж байна...");
    LoadHorseModel(environment.CharacterShader());      // байхгүй бол морь кодоор үүсгэсэн дүрсээрээ
    LoadBearModel(environment.CharacterShader());       // байхгүй бол баавгай кодоор үүсгэсэн дүрсээрээ
    LoadPropModels(environment.VehicleShader());        // assets/buu: автомат буу, үсрэх сум (байхгүй бол кодоор)
#if !defined(__EMSCRIPTEN__)
    EnsureMissionAssets(0); // (хөтөч: унаа, модны файлууд ар талд татагдаж, анх аймагт орохдоо ачаалагдана)
#endif
    Splash::Step(0.86f, "Дуу ачаалж байна...");
    Audio::Init();
    Splash::Step(0.94f, "Газрын зургийг бэлтгэж байна...");
    LoadProgress(progress, (int)Provinces().size());
    LangInit(progress.language); // (бүсээр эсвэл тоглогчийн сонголтоор)
    InLayoutLoad(progress.touchLayout); // утасны товчнуудын тоглогчийн байрлал
    Audio::SetVolume(progress.sound ? kSoundLevels[std::clamp(progress.soundLevel, 0, 3)] : 0.0f);
    // Компьютерт (утас биш) видео картын хүчээр график сонгоно: тоглогч цэснээс сонгоогүй үед
    if (options.graphics < 0 && progress.graphicsAuto && !InTouchMode()) progress.graphics = RecommendedGraphics();
    environment.SetQuality(options.graphics >= 0 ? options.graphics : progress.graphics);
    if (progress.netTag < 1000 || progress.netTag > 9999)
    {
        progress.netTag = GetRandomValue(1000, 9999);
    }
    config.touchAimAssist = progress.aimAssist;
    mapScreen.SelectNextTarget(progress);
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__) && !defined(ZM_IOS)
    // Компьютер: хадгалсан сонголтоор бүтэн дэлгэц (туршилтын горимд цонхоор).
    if (progress.fullscreen && !options.screenshotPath && !options.touch) SetFullscreen(true);
    if (!options.screenshotPath) ApplyFrameLimit(); // (туршилт хязгааргүй)
#endif
    mapScreen.Preload(); // дэвсгэр зураг, аймгуудын дүрс: эхний кадрыг гацаахгүй
    // Данс (нэвтрэх, аймгийн эрх, төлбөр): туршилтын горимд идэвхгүй (--api заасан бол идэвхтэй)
    Account::Init(!options.screenshotPath || options.apiBase, options.apiBase ? options.apiBase : "");
    if (const char* screen = options.screenshotPath ? std::getenv("ZM_ACCOUNT_SCREEN") : nullptr) Account::TestScreen(screen); // туршилт
    // Туршилт: нэвтэрсэн мэт (ZM_FAKE_ACCOUNT=<XP>): данс, Gold-ын товч, зэргийн харагдацыг шалгахад
    if (options.screenshotPath)
    {
        if (const char* fake = std::getenv("ZM_FAKE_ACCOUNT")) Account::TestSignIn("Лхагваа", 12450, std::atoi(fake));
        if (const char* rooms = std::getenv("ZM_FAKE_ROOMS"))
        {
            // Тулааны өрөөний жагсаалтын харагдац (сервергүй)
            Account::TestRoomList(std::atoi(rooms));
            roomBrowserOpen = true;
            roomBrowserRefresh = 1e9;
        }
    }
    GameLog::Init(!options.screenshotPath || options.apiBase); // (туршилт: локал сервертэй үед л)
    Splash::Finish();
}

Game::~Game()
{
    for (RenderTexture2D& portrait : portraits)
    {
        if (portrait.id) UnloadRenderTexture(portrait);
    }
    UnloadCharacterModels();
    UnloadHorseModel();
    UnloadBearModel();
    UnloadVehicleModels();
    bulletHoles.Unload();
    UnloadPropModels();
    UnloadSceneryModels();
    Save();
}

void Game::Save() const
{
    // Туршилтын горим тоглогчийн хадгалалтыг өөрчлөхгүй (тусдаа файл заасан бол түүнд хадгална).
    if (!options.screenshotPath || options.savePath)
    {
        SaveProgress(progress);
    }
}

void Game::Run()
{
    // --- Хөгжүүлэлтийн горим: орчныг автоматаар шалгах ---
    const bool benchmark = options.screenshotPath != nullptr;
    Profile::Enable(benchmark); // туршилт: frame-ийн хэсгүүдийн хугацааг хэмжиж төгсгөлд нь хэвлэнэ
    if (benchmark)
    {
        Profile::SetGpuSync(options.gpuSync);
        if (options.gpuTimer) Profile::SetGpuTimer(true);
    }
    if (options.hasSeed)
    {
        // raylib-ийн GetRandomValue (rprand) — тоглоомын бүх санамсаргүй шийдвэр үүгээр (бусад: Rng нь тогтмол үртэй)
        SetRandomSeed(options.seed);
        TraceLog(LOG_INFO, "BENCH: random seed %u", options.seed);
    }
    if (benchmark && options.fixedStep) TraceLog(LOG_INFO, "BENCH: fixed simulation step 1/60 s");
    const int warmupFrames = options.warmup;
    int endFrame = warmupFrames + std::max(1, options.frames);
    int frame = 0;
    double measureStart = 0.0;
    if (benchmark && options.campaignMap)
    {
        // Аяны газрын зургийн дэлгэцийг шалгах: сонгосон аймгийг тодруулна.
        mapScreen.Select(std::clamp(options.province - 1, 0, (int)Provinces().size() - 1));
        if (options.characterSelect)
        {
            pendingProvince = mapScreen.Selected();
            characterChoice = progress.leaderSkin;
            if (const char* skin = std::getenv("ZM_SKIN")) characterChoice = std::clamp(std::atoi(skin), 0, kLeaderSkinCount - 1);
            characterSelectOpen = true;
        }
    }
    else if (benchmark)
    {
        StartMission(std::clamp(options.province - 1, 0, (int)Provinces().size() - 1));
        EnableCursor(); // туршилтын цонх хэрэглэгчийн хулганыг түгжихгүй
        if (options.member >= 1 && options.member <= kTeamSize)
        {
            const bool switched = SwitchMember(options.member - 1, false) || options.member - 1 == activeMember;
            TraceLog(LOG_INFO, "TEAM: switch to member %d %s, weapon %s", options.member, switched ? "ok" : "FAILED",
                     arsenal.Spec().name);
        }
        if (options.hasPose)
        {
            player.Teleport({ options.x, world.GroundHeight(options.x, options.z), options.z });
            camera.Snap(player.Position());
            world.Stream(player.Position(), true);
        }
        if (options.thirdPerson) progress.firstPerson = false;

        camera.SetView(options.yawDegrees * DEG2RAD, options.pitchDegrees * DEG2RAD);
        if (options.cameraDistance > 0.0f) camera.SetDistance(options.cameraDistance);
        if (options.ride >= 1 && options.ride <= garage.Count())
        {
            garage.Mount(options.ride - 1); // туршилт: унаад шууд урагш явна
            if (IsHelicopter(garage.At(options.ride - 1).type)) garage.SetLift(options.ride - 1, true); // (нисдэг тэрэг: хөөрнө)
            if (options.hasPose)
            {
                garage.Place(options.ride - 1, { options.x, world.GroundHeight(options.x, options.z), options.z },
                             (options.rideHeading > -999.0f ? options.rideHeading : options.yawDegrees) * DEG2RAD);
                if (options.crashTest >= 0 && options.crashTest < garage.Count())
                {
                    const float h = (options.rideHeading > -999.0f ? options.rideHeading : options.yawDegrees) * DEG2RAD;
                    const float tx = options.x + std::sin(h) * 25.0f, tz = options.z + std::cos(h) * 25.0f;
                    garage.Place(options.crashTest, { tx, world.GroundHeight(tx, tz), tz }, h + PI * 0.5f);
                }
            }
        }
        if (options.fullMapZoom > 0.0f)
        {
            fullMap.Open(world, player);
            fullMap.SetZoom(options.fullMapZoom);
        }
        journalOpen = options.journal;
        if (options.shop) OpenShop();
        if (options.pause) OpenPause();
        if (options.airstrike)
        {
            airstrike.Start(player.Position(), camera.Yaw()); // туршилт: бөмбөгдөлтийн кино
            state = GameState::Airstrike;
        }

        if (options.soldiers > 0)
        {
            ResetSquad(options.soldiers);
        }
        if (options.squadExact >= 0)
        {
            // Туршилт: AI цэргийн бодит тоо. Багийн гишүүд (тоглогчийн удирдаагүй хоёр) эхэлж, үлдсэн нь элсүүлсэн цэрэг.
            const int members = std::min(options.squadExact, kTeamSize - 1);
            squad.Reset(options.squadExact - members, player.Position(), world);
            int added = 0;
            for (int member = 0; member < kTeamSize && added < members; ++member)
            {
                if (member == activeMember) continue;
                const Vector3 origin = player.Position();
                Vector3 position = { origin.x + (member == kSniperMember ? 5.5f : -5.5f), origin.y, origin.z - 4.0f };
                world.ResolveHorizontal(position, config.playerRadius, config.playerHeight, 0.0f);
                position.y = world.GroundHeight(position.x, position.z);
                squad.AddMember(member, position, player.Facing(), player.MaxHealth(), player.MaxHealth());
                ++added;
            }
        }
        {
            // Бодит цэргийн тоо (--soldiers N нь N элсүүлсэн + багийн 2 гишүүн; заагаагүй бол хадгалалтын тоо)
            int members = 0, alive = 0;
            for (const Soldier& soldier : squad.All())
            {
                members += soldier.member >= 0;
                alive += soldier.alive;
            }
            TraceLog(LOG_INFO, "SQUAD SETUP: --soldiers %d, --squad %d -> actual %d AI soldiers (%d team members, %d recruits), %d alive",
                     options.soldiers, options.squadExact, squad.Total(), members, squad.Total() - members, alive);
        }
        if (options.heliRoof) PlaceHelicopterOnRoof();

        InSetTestMove({ options.moveRight, options.moveForward });
        if (options.demo)
        {
            player.SetPoseDemo(options.demoMove, options.demoPhase, options.demoAim, options.demoAction);
            player.SetPoseDemoExtra(options.demoDirection, options.demoReload);
        }
        if (options.stance == 1) player.SetStance(Stance::Crouch);
        if (options.stance == 2) player.SetStance(Stance::Prone);
        if (options.stance == 3) player.TakeDamage(player.Health() * 10.0f + 1000.0f); // туршилт: унасан
        if (options.hold >= 1 && options.hold <= arsenal.SlotCount())
        {
            arsenal.Select(arsenal.SlotWeapon(options.hold - 1));
        }

        if (options.weapon >= 1 && options.weapon <= (int)WeaponType::Count)
        {
            arsenal.Select((WeaponType)(options.weapon - 1));

            // Хутганы дүрмийг төрөл бүр дээр шалгана: биед 5, толгойд 2 цохилт.
            for (int type = 0; type < 3; ++type)
            {
                int counts[2] = { 0, 0 };
                for (int head = 0; head < 2; ++head)
                {
                    horde.Spawn((ZombieType)type, { 120.0f, 0.0f, 120.0f }, params);
                    const int last = horde.Count() - 1; // сүүлд нэмсэн
                    while (horde.At(last).IsAlive() && counts[head] < 50)
                    {
                        horde.DamageFraction(last, head ? kKnifeHeadFraction : kKnifeBodyFraction);
                        ++counts[head];
                    }
                }
                TraceLog(LOG_INFO, "SELFTEST: knife on zombie type %d: body %d stabs, head %d stabs", type, counts[0],
                         counts[1]);
            }
            int coins = 0, kills = 0;
            horde.TakeRewards(coins, kills); // туршилтын зомбины шагналыг тооцохгүй
        }

        // Туршилтын зомбинууд: тоглогчийн урд талд хагас тойргоор, гурван төрлөөр.
        // Эхний хоёрыг шууд устгаж үхэх хөдөлгөөнийг, дараагийн хоёрыг шархдуулж цочрохыг шалгана.
        const float yaw = options.yawDegrees * DEG2RAD;
        for (int i = 0; i < options.zombies; ++i)
        {
            const float angle = yaw + ((float)(i % 9) - 4.0f) * 0.2f;
            const float nearest = options.weapon == 5 ? 13.0f : 4.5f; // гранатын туршилтад холоос ирнэ
            const float distance = nearest + (float)(i / 9) * 2.2f + (float)(i % 2) * 0.8f;
            const Vector3 origin = player.Position();
            Vector3 position = { origin.x + std::sin(angle) * distance, 0.0f, origin.z + std::cos(angle) * distance };
            position.y = world.GroundHeight(position.x, position.z);
            horde.Spawn((ZombieType)(i % 3), position, params);
            if (options.weapon > 0) continue; // зэвсгийн туршилтад бүгд амьд үлдэнэ
            const int last = horde.Count() - 1;
            if (i < 2) horde.Damage(last, 1.0e6f);
            else if (i < 4) horde.Damage(last, 1.0f);
        }
        const int bears = std::abs(options.bears); // (сөрөг: үхэх хөдөлгөөний туршилт)
        for (int i = 0; i < bears; ++i)
        {
            const float angle = yaw + ((float)i - 0.5f * (float)(bears - 1)) * 0.3f;
            const Vector3 origin = player.Position();
            Vector3 position = { origin.x + std::sin(angle) * 14.0f, 0.0f, origin.z + std::cos(angle) * 14.0f };
            position.y = world.GroundHeight(position.x, position.z);
            horde.SpawnBear(position, params, angle + PI * 0.5f); // (туршилт: хажуугаараа харагдана)
            if (options.bears < 0) horde.Damage(horde.Count() - 1, 1.0e6f);
        }
        for (int i = 0; i < 6 && options.zombies > 0 && options.weapon == 0; ++i)
        {
            particles.Blood({ player.Position().x, 1.4f, player.Position().z + 4.5f }, { 0.0f, 0.3f, -1.0f }, 6);
        }
    }

    while (!AppShouldClose())
    {
        if (benchmark)
        {
            if (frame == warmupFrames)
            {
                measureStart = GetTime();
                Profile::BeginMeasurement(); // (BENCH ба PROFILE ижил кадруудыг хэмжинэ)
            }
            // Автомат тоглолт: үе дуусмагц (эсвэл тоглогч үхвэл) удаан хүлээлгүй дуусгана.
            if (options.autoPlay && state != GameState::Playing && endFrame > frame + 20)
            {
                endFrame = frame + 20;
            }
            if (frame == endFrame)
            {
                const int measuredFrames = std::max(1, endFrame - warmupFrames);
                const double seconds = GetTime() - measureStart;
                TraceLog(LOG_INFO,
                         "BENCH: %d measured frames after %d warm-up frames; %.1f fps average (%.2f ms/frame), %d terrain chunks drawn, %d colliders, %d zombies, "
                         "%d kills, hp %d, player at (%.1f, %.1f) %s boundary, %d terrain meshes loaded",
                         measuredFrames, warmupFrames, (double)measuredFrames / seconds, 1000.0 * seconds / (double)measuredFrames,
                         world.DrawnChunks(), world.ObstacleCount(), horde.AliveCount(), missionKills,
                         (int)player.Health(), player.Position().x, player.Position().z,
                         world.InsideBoundary(player.Position().x, player.Position().z) ? "inside" : "OUTSIDE",
                         world.LoadedTerrainMeshes());
                TraceLog(LOG_INFO, "MISSION: stage %d, %d of %d objectives done, state %s, coins %d, squad %d",
                         provinceIndex + 1, mission.CompletedCount(), mission.ObjectiveCount(),
                         state == GameState::Won ? "WON" : state == GameState::Lost ? "LOST" : "PLAYING", progress.coins,
                         squad.Total());
                if (squad.Total() > 0)
                {
                    // Цэргүүд тоглогчтой нэг "өрөөнд" (эсвэл хамт гадаа) байгаа эсэх
                    const int playerRoom = world.InteriorAt(player.Position().x, player.Position().z);
                    int together = 0;
                    for (const Soldier& soldier : squad.All())
                    {
                        together += world.InteriorAt(soldier.mover.position.x, soldier.mover.position.z) == playerRoom;
                    }
                    TraceLog(LOG_INFO, "SQUAD: player room %d, %d of %d soldiers in the same room", playerRoom, together,
                             squad.Total());
                }
                if (garage.IsDriving())
                {
                    const Vehicle& vehicle = garage.At(garage.Driven());
                    TraceLog(LOG_INFO, "RIDE: %s speed %.1f m/s (%.0f km/h), limit here %.1f m/s, surface %d",
                             SpecFor(vehicle.type).name, vehicle.speed, vehicle.speed * 3.6f, garage.DrivenMaxSpeed(),
                             (int)garage.DrivenSurface());
                }
                TraceLog(LOG_INFO, "CLIMB: player height %.2f above ground %.2f, traversing %d, interior %d", player.Position().y,
                         world.GroundHeight(player.Position().x, player.Position().z), (int)player.IsTraversing(),
                         world.InteriorAt(player.Position().x, player.Position().z));
                if (teamVehicle >= 0)
                {
                    const Vehicle& escort = garage.At(teamVehicle);
                    int riders = 0;
                    for (const Soldier& soldier : squad.All()) riders += soldier.riding == teamVehicle;
                    TraceLog(LOG_INFO, "ESCORT: team in %s with %d riders, speed %.1f m/s, %.1f m behind the player, %s",
                             SpecFor(escort.type).name, riders, escort.speed,
                             HorizontalDistance(escort.position, player.Position()),
                             garage.Escort() == teamVehicle ? "driving" : "boarding");
                }
                Image image = ViewCapture();
                ExportImage(image, options.screenshotPath);
                UnloadImage(image);
                break;
            }
            ++frame;
        }

        // Кадрын хугацаа: жижиг савлагааг зөөлрүүлнэ (хөдөлгөөн тэгш, "чичрэхгүй"); огцом өөрчлөлтийг шууд авна.
        // 20 FPS хүртэл бодит хурдаар (өмнө нь 30-аас доош FPS-д тоглоом бүхэлдээ удааширч, FPS хэлбэлзэхэд хурд нь
        // хэлбэлздэг байв). Цонх гацах үед (чирэх г.м.) том dt-ээс болж хана нэвтлэхээс сэргийлж 1/20 с-ээр хязгаарлана.
        {
            const float raw = GetFrameTime();
            if (raw > 0.0f)
            {
                if (raw > smoothFrameTime * 1.8f || raw < smoothFrameTime * 0.55f) smoothFrameTime = raw;
                else smoothFrameTime += (raw - smoothFrameTime) * 0.3f;
            }
        }
        const float rawDt = benchmark ? (options.fixedStep ? 1.0f / 60.0f : GetFrameTime()) : smoothFrameTime;
        const float dt = std::min(rawDt, 1.0f / 20.0f) * (benchmark ? options.timeScale : 1.0f);

        // Мэдрэгчтэй дэлгэцийн товчлуурууд ба гар, хулганы оролтыг нэгтгэнэ.
        touchState = MakeTouchState();
        InBeginFrame(touchState);
        if (options.screenshotPath)
        {
            // Туршилт: ZM_CLICKS="кадр:x:y,..." (дэлгэцийн координат) тэр кадрт хулганаар дарна
            static const char* clicks = std::getenv("ZM_CLICKS");
            for (const char* at = clicks; at && *at;)
            {
                int clickFrame = 0, x = 0, y = 0;
                if (std::sscanf(at, "%d:%d:%d", &clickFrame, &x, &y) == 3 && clickFrame == frame)
                {
                    TraceLog(LOG_INFO, "TEST: click %d,%d at frame %d", x, y, frame);
                    InTestClick({ (float)x, (float)y });
                }
                at = std::strchr(at, ',');
                if (at) ++at;
            }
        }
        // Данс: өөр төхөөрөмж дээр нэвтэрсэн бол (нэг зэрэг нэг л төхөөрөмж) даалгаврыг зогсоож газрын зураг руу
        Account::Tick();
        {
            std::string note;
            if (Account::TakeNotice(note)) SetNotice(note, 5.0f); // (баталгаажаагүй тул олгоогүй шагнал г.м.)
        }
        if (Account::TakeKicked() && state != GameState::Map)
        {
            if (paused) ClosePause();
            ReturnToMap();
        }
        if (!benchmark || options.coopTest) UpdateNetwork(dt);

        // ESC (утсан дээр "буцах" товч): нээлттэй цонхыг (даалгаврын журнал, газрын зураг) хаана; цонхгүй бол гарна.
        if (chatOpen && (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_BACK)))
        {
            CloseChat(); // (тоглоомын цэс нээхгүй)
        }
        else if (endDialog.open && state == GameState::Map && (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_BACK)))
        {
            endDialog.open = false;
        }
        else if (InKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_BACK))
        {
            if (state == GameState::Map && !paused && Account::Back())
            {
                // данс, төлбөрийн цонх: өмнөх цонх руу буцна
            }
            else if (state == GameState::Map && mapScreen.DialogOpen())
            {
                mapScreen.CloseDialog(); // сайжруулалт авах уу? цонх
            }
            else if (codeEntryOpen)
            {
                codeEntryOpen = false; // өрөөний код оруулах цонх
            }
            else if (roomBrowserOpen && !roomBrowserJoining)
            {
                roomBrowserOpen = false; // тулааны өрөөний жагсаалт
            }
            else if (characterSelectOpen)
            {
                characterSelectOpen = false; // дүр сонгох цонх: газрын зураг руу буцна
            }
            else if (paused)
            {
                ClosePause();
            }
            else if (roomPanelOpen)
            {
                roomPanelOpen = false;
                LockCursor();
            }
            else if (journalOpen)
            {
                CloseJournal();
            }
            else if (shopOpen)
            {
                CloseShop();
            }
            else if (fullMap.IsOpen())
            {
                fullMap.Close();
                LockCursor();
            }
            else if (benchmark)
            {
                TraceLog(LOG_INFO, "BENCH: stopped early by the ESC key at frame %d", frame);
                break;
            }
            else
            {
                OpenPause(); // тоглоомын цэс: шууд гарахгүй
            }
        }
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__) && !defined(ZM_IOS)
        if (IsKeyPressed(KEY_F11)) SetFullscreen(!progress.fullscreen);
#endif
        // Хөтөч: өөр tab руу шилжих, ESC зэргээр хулганы түгжээ алдагдвал тоглоомын цэсийг нээнэ
        // (эс бөгөөс хулганы сум гарч ирээд харах чиглэл удирдагдахгүй). "Үргэлжлүүлэх" нь дахин түгжинэ.
        if (WebPointerLockLost() && state == GameState::Playing && !paused && !InTouchMode()) OpenPause();
        if (paused)
        {
            UpdatePauseMenu();
            if (quitRequested) break;
            // Ганцаараа: тоглоом түр зогсоно. Хамтарсан тоглолтод нөгөө тоглогч үргэлжлүүлж байгаа тул ертөнц
            // хөдөлсөөр (snapshot, зомби), зөвхөн энэ тоглогчийн оролт хаагдана.
            if (!(net.Connected()))
            {
                Draw();
                continue;
            }
            InSetMuted(true);
        }

        switch (state)
        {
        case GameState::Map:
            UpdateMap();
            break;
        case GameState::Playing:
            // Q: даалгаврын журнал. M: бүтэн дэлгэцийн газрын зураг. Аль нэг нь нээлттэй үед тоглоом түр зогсож,
            // хулганы заагч гарч ирнэ; камер эргэхгүй, буудлага явагдахгүй.
            if (shopOpen)
            {
                UpdateShopMenu(); // дэлгүүрийн цэс: тоглоом түр зогсоно
                // Хамтарсан тоглолт: нөгөө тоглогч үргэлжлүүлж байгаа тул ертөнц хөдөлсөөр (энэ тоглогчийн оролтгүй)
                if (shopOpen && net.Connected())
                {
                    InSetMuted(true);
                    UpdateMission(dt);
                }
                break;
            }
            if (InLayoutEditing())
            {
                // Утасны товч байрлуулах цэс: ганцаараа тоглож байвал зогсоно, хамтын тоглолтод ертөнц хөдөлсөөр
                if (net.Connected())
                {
                    InSetMuted(true);
                    UpdateMission(dt);
                }
                break;
            }
            if (InLayoutTakeSaved())
            {
                progress.touchLayout = InLayoutText();
                Save();
                SetNotice("Товчнуудын байрлал хадгалагдлаа", 2.0f);
            }
            if (UpdateSeatChoice())
            {
                // Суудал сонгох цонх: ертөнц хөдөлсөөр, энэ тоглогчийн оролтгүй
                InSetMuted(true);
                UpdateMission(dt);
                break;
            }
            if (UpdateChat(dt))
            {
                // Чат бичиж байна: ертөнц хөдөлсөөр, энэ тоглогчийн оролтгүй
                InSetMuted(true);
                UpdateMission(dt);
                break;
            }
            if (InKeyPressed(KEY_Q) && !fullMap.IsOpen())
            {
                if (journalOpen)
                {
                    CloseJournal();
                }
                else
                {
                    journalOpen = true;
                    EnableCursor();
                }
            }
            else if ((InKeyPressed(KEY_L) || (InTouchMode() && InMousePressed(MOUSE_BUTTON_LEFT) && !roomPanelOpen &&
                                              RoomPanelAllowed() && !battleActive &&
                                              CheckCollisionPointRec(InPointer(), RoomChipRect()))) &&
                     !journalOpen && !fullMap.IsOpen() && (roomPanelOpen || RoomPanelAllowed()))
            {
                roomPanelOpen = !roomPanelOpen;
                roomPanelJustOpened = roomPanelOpen;
                if (roomPanelOpen) EnableCursor();
                else LockCursor();
            }
            else if (InKeyPressed(KEY_M) && !journalOpen)
            {
                if (fullMap.IsOpen())
                {
                    fullMap.Close();
                    LockCursor();
                }
                else
                {
                    fullMap.Open(world, player); tutorialMapSeen = true;
                    EnableCursor();
                }
            }

            if (roomPanelOpen && !RoomPanelAllowed())
            {
                roomPanelOpen = false;
                LockCursor();
            }
            if (roomPanelOpen)
            {
                // Өрөөний цонх: ертөнц хөдөлсөөр, энэ тоглогчийн оролтгүй
                if (!roomPanelJustOpened) UpdateRoomPanel();
                roomPanelJustOpened = false;
                InSetMuted(true);
                UpdateMission(dt);
            }
            else if (journalOpen)
            {
                // түр зогссон (хамтарсан тоглолтод ертөнц хөдөлсөөр, оролтгүй)
                if (net.Connected())
                {
                    InSetMuted(true);
                    UpdateMission(dt);
                }
            }
            else if (fullMap.IsOpen())
            {
                std::vector<MapMarker> mapMarkers;
                CollectMapMarkers(mapMarkers);
                fullMap.SetMarkers(mapMarkers);
                fullMap.Update(world, player);
                Vector2 point;
                bool clear = false;
                if (fullMap.TakeWaypoint(point, clear))
                {
                    if (clear) navigator.Clear();
                    else navigator.SetTarget(world, player.Position(), point); // хөтлөх замыг тооцно
                }
                if (net.Connected())
                {
                    InSetMuted(true);
                    UpdateMission(dt);
                }
            }
            else
            {
                HandlePingInput(dt);
                HandleAbilityInput(dt);
                UpdateMission(dt);
            }
            break;
        case GameState::Airstrike:
            UpdateAirstrike(dt);
            break;
        case GameState::Won:
        case GameState::Lost:
            tracers.Update(dt);
            if (InKeyPressed(KEY_ENTER)) ReturnToMap();
            break;
        }
        InSetMuted(false);

        {
            PROFILE_SCOPE("draw (total)");
            Draw();
        }
        Profile::EndFrame();
    }
    Profile::Report(warmupFrames);
    if (benchmark && AppShouldClose())
    {
        TraceLog(LOG_INFO, "BENCH: stopped early because the window was closed at frame %d", frame);
    }
}

void Game::HandleSettingsInput()
{
    if (InKeyPressed(KEY_LEFT_BRACKET)) config.mouseSensitivity -= 0.0005f;
    if (InKeyPressed(KEY_RIGHT_BRACKET)) config.mouseSensitivity += 0.0005f;
    config.mouseSensitivity = Clamp(config.mouseSensitivity, 0.0005f, 0.01f);

    if (InKeyPressed(KEY_MINUS)) config.walkSpeed -= 0.5f;
    if (InKeyPressed(KEY_EQUAL)) config.walkSpeed += 0.5f;
    config.walkSpeed = Clamp(config.walkSpeed, 2.0f, 15.0f);

    if (InKeyPressed(KEY_I)) config.invertY = !config.invertY;
    // F1, F2, F3 нь багийн гишүүд рүү шилжих товч болсон тул тусламж, шалгах горим өөр товчинд.
    // Шалгах горим (мөргөлдөх хүрээ): Ctrl+F4. Дан F4 нь F1–F3-ын хажууд тул санамсаргүй дарагддаг байсан.
    const bool control = InKeyDown(KEY_LEFT_CONTROL) || InKeyDown(KEY_RIGHT_CONTROL);
    if (control && InKeyPressed(KEY_F4)) showDebug = !showDebug;
    if (InKeyPressed(KEY_F10)) showHelp = !showHelp; // (H нь "энд бай" тушаал)
}

// ---------------------------------------------------------------- Газрын зураг

void Game::UpdateMap()
{
    if (endDialog.open)
    {
        UpdateEndDialog(); // (газрын зургийг хаана)
        return;
    }
    if (UpdateVersionCheck()) return;
    // Туршилт (--campaign --api ...): нэвтэрсэн бол сонгосон аймгийг эхлүүлэх хүсэлт (эрх нээх, төлөх цонх)
    static bool accountTestSent = false;
    static double accountTestEnter = 0.0;
    if (options.screenshotPath && options.apiBase && options.journal && accountTestSent && accountTestEnter > 0.0 &&
        GetTime() > accountTestEnter)
    {
        accountTestEnter = 0.0; // --journal: аймаг нээх цонхны үндсэн товчийг нэг удаа дарна (төлөх цонх руу)
        Account::TestEnter();
    }
    static bool cashoutOpened = false;
    if (options.cashout && !cashoutOpened && Account::SignedIn())
    {
        cashoutOpened = true; // туршилт: Gold татах цонх
        Account::OpenCashout();
    }
    if (Account::Update()) return; // нэвтрэх, аймаг нээх, төлөх цонх нээлттэй
    if (options.screenshotPath && options.apiBase && !accountTestSent && Account::SignedIn() && !options.characterSelect &&
        !options.stayOnMap)
    {
        accountTestSent = true;
        accountTestEnter = GetTime() + 1.0;
        Account::RequestStart(mapScreen.Selected(), Provinces()[(size_t)mapScreen.Selected()].name);
        return;
    }
    if (characterSelectOpen)
    {
        UpdateCharacterSelect();
        return;
    }
    if (codeEntryOpen)
    {
        UpdateCodeEntry(); // газрын зургийн товч (1-5, Enter) кодын цифртэй давхцахгүй
        return;
    }
    if (roomBrowserOpen)
    {
        UpdateRoomBrowser();
        return;
    }
    if (!mapScreen.DialogOpen()) UpdateCoopMap(); // сайжруулалтын цонх нээлттэй үед доорх самбар товшигдохгүй
    if (state != GameState::Map) return; // хамтарсан тоглолт эхэлсэн
    bool changed = ShopSync(progress); // серверээс авсан сайжруулалт
    const MapScreen::Result result = mapScreen.Update(progress, changed);
    if (changed)
    {
        Save();
    }
    // Эхлээд 1-р дайчны дүрийг сонгоно (сүүлд сонгосон нь урьдчилан тэмдэглэгдсэн). Дараа нь данстай үед аймгийн
    // эрхийг сервер шалгаж (үнэгүй эрх, төлбөр), нээлттэй өрөөний Gold-ыг авна: дүр сонгохоос буцвал Gold хасагдахгүй.
    if (result == MapScreen::Result::StartMission)
    {
        skinPicked = false;
        OpenCharacterSelect(mapScreen.Selected(), false);
    }
    const int approved = Account::TakeApproved();
    if (approved >= 0)
    {
        if (skinPicked)
        {
            if (progress.leaderSkin != pendingSkin)
            {
                progress.leaderSkin = pendingSkin;
                Save();
            }
            StartMission(approved);
        }
        else OpenCharacterSelect(approved, true); // дүр сонгоогүй байхад зөвшөөрөгдсөн (туршилт)
        skinPicked = false;
    }
}

void Game::OpenCharacterSelect(int province, bool approved)
{
    pendingProvince = province;
    pendingApproved = approved;
    mapScreen.Select(province);
    characterChoice = LeaderSkinOffered(progress.leaderSkin) ? progress.leaderSkin : 0;
    characterSelectOpen = true;
}

Rectangle Game::CharacterCardRect(int skin) const
{
    // Бүх дүр нэг мөрөнд багтана (өндөр нь тогтмол: 3D дүр картандаа таарна)
    const float gap = 24.0f, height = 400.0f;
    const int count = kLeaderSkinChoiceCount;
    int slot = 0;
    while (slot < count && kLeaderSkinChoices[slot] != skin) ++slot;
    const float width = std::min(300.0f, ((float)ViewWidth() - 64.0f - gap * (float)(count - 1)) / (float)count);
    const float left = ((float)ViewWidth() - (width * (float)count + gap * (float)(count - 1))) * 0.5f;
    return { left + (float)slot * (width + gap), 120.0f, width, height };
}

Rectangle Game::CharacterStartRect() const
{
    return { (float)ViewWidth() * 0.5f - 130.0f, 560.0f, 260.0f, 58.0f };
}

Rectangle Game::CharacterBackRect() const
{
    return { 24.0f, 24.0f, 150.0f, 50.0f };
}

void Game::UpdateCharacterSelect()
{
    int slot = 0;
    while (slot < kLeaderSkinChoiceCount && kLeaderSkinChoices[slot] != characterChoice) ++slot;
    if (slot >= kLeaderSkinChoiceCount) slot = 0;
    if (InKeyPressed(KEY_LEFT) || InKeyPressed(KEY_A)) slot = (slot + kLeaderSkinChoiceCount - 1) % kLeaderSkinChoiceCount;
    if (InKeyPressed(KEY_RIGHT) || InKeyPressed(KEY_D)) slot = (slot + 1) % kLeaderSkinChoiceCount;
    for (int k = 0; k < kLeaderSkinChoiceCount && k < 9; ++k)
    {
        if (InKeyPressed(KEY_ONE + k)) slot = k; // 1, 2, 3 товч
    }
    characterChoice = kLeaderSkinChoices[slot];
    bool start = InKeyPressed(KEY_ENTER) || InKeyPressed(KEY_KP_ENTER) || InKeyPressed(KEY_SPACE);
    if (InMousePressed(MOUSE_BUTTON_LEFT))
    {
        const Vector2 pointer = InPointer();
        for (const int skin : kLeaderSkinChoices)
        {
            if (CheckCollisionPointRec(pointer, CharacterCardRect(skin))) characterChoice = skin;
        }
        if (CheckCollisionPointRec(pointer, CharacterStartRect())) start = true;
        if (CheckCollisionPointRec(pointer, CharacterBackRect()))
        {
            characterSelectOpen = false; // газрын зураг руу буцна
            return;
        }
    }
    if (!start) return;
    // Онцгой дүр: Gold-ийг сервер аймаг эхлэхэд авна; хүрэлцэхгүй бол Gold авах цонх
    const bool premium = Account::Enabled() && !pendingApproved && Account::PremiumSkin(characterChoice);
    if (premium && Account::GoldAvailable() < Account::SkinPrice(characterChoice))
    {
        Account::OpenGoldShop();
        return;
    }
    characterSelectOpen = false;
    if (pendingApproved || !Account::Enabled())
    {
        if (progress.leaderSkin != characterChoice)
        {
            progress.leaderSkin = characterChoice;
            Save();
        }
        StartMission(pendingProvince);
        return;
    }
    // Сервер зөвшөөрмөгц (TakeApproved) энэ дүрээр эхэлнэ (онцгой дүрийг төлөгдсөний дараа л хадгална)
    skinPicked = true;
    pendingSkin = characterChoice;
    Account::RequestStart(pendingProvince, Provinces()[(size_t)pendingProvince].name, characterChoice);
}

void Game::DrawCharacterSelect() const
{
    const int width = ViewWidth(), height = ViewHeight();
    // Бүтэн дэлгэцийн дэвсгэр (доорх газрын зургийг цэвэрлэж, 3D-д гүний buffer шинээр)
    rlDrawRenderBatchActive();
    ClearBackground(Ui::kBgDeep);
    DrawRectangleGradientV(0, 0, width, height, Ui::kBg, Ui::kBgDeep);
    // Дэвсгэрийн тактикийн тор
    for (int gx = 40; gx < width; gx += 40) DrawRectangle(gx, 0, 1, height, Fade(WHITE, 0.025f));
    for (int gy = 40; gy < height; gy += 40) DrawRectangle(0, gy, width, 1, Fade(WHITE, 0.025f));
    const char* title = "ДҮРЭЭ СОНГО";
    const int titleWidth = Ui::MeasureDisplay(title, 32, 0.1f);
    Ui::TextDisplay(title, (width - titleWidth) / 2, 44, 32, Ui::kText, 0.1f);
    DrawRectangle(width / 2 - 24, 84, 48, 3, Ui::kAccent);
    const char* subtitle = "1-р дайчин энэ дүрээр тоглоно";
    Ui::Text(subtitle, (width - Ui::Measure(subtitle, 15)) / 2, 94, 15, Ui::kTextDim);

    for (const int skin : kLeaderSkinChoices)
    {
        const Rectangle card = CharacterCardRect(skin);
        const bool selected = skin == characterChoice;
        Ui::Panel(card, selected ? Color{ 30, 42, 58, 236 } : Color{ 20, 30, 43, 220 });
        if (selected)
        {
            DrawRectangleGradientV((int)card.x + 1, (int)(card.y + card.height * 0.55f), (int)card.width - 2, (int)(card.height * 0.45f) - 1,
                                   Fade(Ui::kAccent, 0.0f), Fade(Ui::kAccent, 0.16f));
            Ui::Outline(card, Fade(Ui::kAccent, 0.7f), 1.0f);
            Ui::CornerBrackets(card, Ui::kAccent, 18.0f, 3.0f);
        }
    }

    // 3D: хоёр дүр картуудынхаа дотор аажим эргэнэ (жинхэнэ загвар, буу барьсан)
    Camera3D camera = {};
    camera.position = { 0.0f, 0.85f, 8.0f }; // дүр картын дотор: хөл нь нэрийн дээр, толгой нь дээд ирмэгийн доор
    camera.target = { 0.0f, 0.65f, 0.0f };
    camera.up = { 0.0f, 1.0f, 0.0f };
    camera.fovy = 30.0f;
    camera.projection = CAMERA_PERSPECTIVE;
    environment.SetTimeOfDay(0.3f); // өдрийн гэрэл
    environment.ClearShadow();
    BeginMode3D(camera);
    rlEnableDepthTest();
    environment.Begin(camera);
    for (const int skin : kLeaderSkinChoices)
    {
        // Картын төвийн дэлгэцийн x-ийг ертөнцийн x болгоно (камерын фокусын хавтгай дээр)
        const Rectangle card = CharacterCardRect(skin);
        const float screenX = (card.x + card.width * 0.5f) / (float)width * 2.0f - 1.0f;
        const float halfWidth = std::tan(camera.fovy * 0.5f * DEG2RAD) * camera.position.z * (float)width / (float)height;
        const float worldX = screenX * halfWidth;
        const HumanoidLook look = TeamMemberLook(0, skin);
        HumanoidPose pose = MakeSoldierPose(0.0f, 0.0f, true, (float)GetTime() + (float)skin, 0.0f, look.held);
        const float facing = (float)GetTime() * 0.5f + (skin == characterChoice ? 0.0f : 0.6f);
        DrawHumanoid({ worldX, 0.0f, 0.0f }, facing, 1.0f, pose, look, true);
    }
    environment.End();
    EndMode3D();

    for (const int skin : kLeaderSkinChoices)
    {
        const Rectangle card = CharacterCardRect(skin);
        const char* name = LeaderSkinName(skin);
        const bool selected = skin == characterChoice;
        Ui::TextDisplay(name, (int)(card.x + (card.width - (float)Ui::MeasureDisplay(name, 24, 0.08f)) / 2.0f), (int)(card.y + card.height) - 44,
                        24, selected ? Ui::kAccent : Ui::kText, 0.08f);
        if (Account::Enabled() && Account::PremiumSkin(skin))
        {
            // Онцгой дүр: аймаг эхлүүлэх бүрийн үнэ (картын дээд буланд)
            const char* price = TextFormat("%d Gold", Account::SkinPrice(skin));
            const float chipWidth = (float)Ui::MeasureBold(price, 16) + 20.0f;
            const Rectangle chip = { card.x + card.width - chipWidth - 10.0f, card.y + 10.0f, chipWidth, 28.0f };
            Ui::Fill(chip, { 40, 30, 8, 230 });
            Ui::Stroke(chip, 1.5f, Ui::kAccent);
            Ui::TextBold(price, (int)chip.x + 10, (int)chip.y + 5, 16, Ui::kAccent);
        }
    }
    {
        // Газрын зураг руу буцах (утсан дээр ESC байхгүй)
        const Rectangle back = CharacterBackRect();
        const bool hover = !InTouchMode() && CheckCollisionPointRec(InPointer(), back);
        Ui::Button(back, "", Ui::ButtonKind::Secondary, hover);
        const float cy = back.y + back.height * 0.5f;
        const Color ink = hover ? Ui::kAccent : Ui::kText;
        DrawLineEx({ back.x + 20.0f, cy }, { back.x + 36.0f, cy }, 3.0f, ink);
        DrawLineEx({ back.x + 20.0f, cy }, { back.x + 28.0f, cy - 8.0f }, 3.0f, ink);
        DrawLineEx({ back.x + 20.0f, cy }, { back.x + 28.0f, cy + 8.0f }, 3.0f, ink);
        Ui::TextDisplay("БУЦАХ", (int)back.x + 48, (int)cy - 11, 20, ink, 0.08f);
    }
    const Rectangle button = CharacterStartRect();
    const bool unaffordable = Account::Enabled() && !pendingApproved && Account::PremiumSkin(characterChoice) &&
                              Account::GoldAvailable() < Account::SkinPrice(characterChoice);
    const char* label = !unaffordable ? "ЭХЛЭХ" : Account::GoldShop() ? "GOLD АВАХ" : "GOLD ХҮРЭЛЦЭХГҮЙ";
    Ui::Button(button, label, Ui::ButtonKind::Primary, !InTouchMode() && CheckCollisionPointRec(InPointer(), button), 26);
    if (!InTouchMode())
    {
        const char* hint = "← → сонгох     ENTER эхлэх     ESC буцах";
        Ui::Text(hint, (width - Ui::Measure(hint, 14)) / 2, height - 40, 14, Ui::kTextDim);
    }
}

void Game::RenderPortraits() const
{
    if (portraitSkin == progress.leaderSkin && portraits[0].id) return;
    portraitSkin = progress.leaderSkin;
    Camera3D view = {};
    view.position = { 0.0f, 1.62f, 1.15f }; // толгой, мөр (дүр 1 м-ийн хуваарьтай, ~1.8 м өндөр)
    view.target = { 0.0f, 1.56f, 0.0f };
    view.up = { 0.0f, 1.0f, 0.0f };
    view.fovy = 30.0f;
    view.projection = CAMERA_PERSPECTIVE;
    // Өдрийн гэрэлтэй, сүүдэргүй зурна (дараа нь тоглолтын цагийг буцаана; сүүдэр энэ кадрт дахин зурагдана)
    environment.SetTimeOfDay(0.3f);
    environment.ClearShadow();
    for (int member = 0; member < 3; ++member)
    {
        if (!portraits[member].id) portraits[member] = LoadRenderTexture(112, 112);
        BeginTextureMode(portraits[member]);
        ClearBackground({ 0, 0, 0, 0 });
        BeginMode3D(view);
        rlEnableDepthTest();
        environment.Begin(view);
        const HumanoidLook look = TeamMemberLook(member, progress.leaderSkin);
        const HumanoidPose pose = MakeSoldierPose(0.0f, 0.0f, true, 0.0f, 0.0f, look.held);
        DrawHumanoid({ 0.0f, 0.0f, 0.0f }, 0.0f, 1.0f, pose, look, true);
        environment.End();
        EndMode3D();
        EndTextureMode();
    }
    environment.SetTimeOfDay(dayClock / kDayLength);
}

void Game::ReturnToMap()
{
    if (state != GameState::Map)
    {
        TraceLog(LOG_INFO, "STEP: left_to_map (%s, %s, battle %d)", coopGuest ? "guest" : AnyGuest() ? "host with a guest" : "host",
                 state == GameState::Won ? "won" : state == GameState::Lost ? "lost" : "playing", (int)battleActive);
    }
    battleActive = hostGone = takeoverBattle = autopilot = autoFire = skirmish = false;
    idleTimer = 0.0f;
    if (Account::CurrentRoomRole() != Account::RoomRole::None) Account::LeaveRoom();
    progress.coins = 0; // тоглолтын зоос тоглолт дуусахад алга болно
    if (coopGuest) LeaveCoop();
    else if (net.GetRole() == Net::Role::Host) { net.Stop(); ResetGuests(); }
    netStopTimer = -1.0f; // (ялагдсан хостын хойшлуулсан зогсоолт: газрын зураг дээр шинэ тулаан хайх холболтыг таслахгүй)
    Save();
    horde.Clear();
    tracers.Clear();
    Audio::StopAll(); // (унааны хөдөлгүүр, мэдэгдэл газрын зураг дээр үргэлжлэхгүй)
    mapScreen.SelectNextTarget(progress);
    EnableCursor();
    state = GameState::Map;
}

// ---------------------------------------------------------------- Даалгавар

namespace
{
    // Газрын өнгө: говь шаргал элсэрхэг, хойд ойт аймаг ногоон (Structures-ийн бүс нутагтай ижил)
    float ProvinceDryness(int province)
    {
        switch (province)
        {
        case 4: case 6: case 9: case 11: case 16: case 17: case 18: return 0.9f; // говь
        case 5: case 7: case 8: case 12: case 19: return 0.0f;                    // ойт
        case 0: case 1: case 2: case 3: return 0.4f;                              // баруун
        default: return 0.25f;
        }
    }

    // Алсын уулсын өндөр: баруун (Алтай, Хангай) өндөр цастай, зүүн тал намхан
    float ProvinceMountains(int province)
    {
        switch (province)
        {
        case 0: case 1: case 2: case 3: case 4: return 1.0f;           // Алтай
        case 5: case 7: case 9: case 6: return 0.85f;                   // Хангай, Хөвсгөл
        case 8: case 10: case 12: case 13: case 14: case 15: case 19: return 0.6f;
        case 11: case 16: case 17: case 18: return 0.45f;              // говь
        default: return 0.35f;                                          // зүүн тал
        }
    }

    // Аймгийн бүс нутгаас хамаарсан цаг агаар: говьд шороон шуурга, хойд уулархаг нутагт цас олонтой.
    WeatherKind PickWeather(int province, int forced)
    {
        if (forced >= 0 && forced <= 4) return (WeatherKind)forced;
        const bool gobi = province == 4 || province == 6 || province == 11 || province == 16 || province == 17 || province == 18;
        const bool north = province == 0 || province == 1 || province == 3 || province == 5 || province == 7 || province == 12;
        const int weights[5] = { 50, 22, gobi ? 4 : 12, north ? 14 : 5, gobi ? 26 : 4 };
        int total = 0;
        for (int w : weights) total += w;
        int roll = GetRandomValue(0, total - 1);
        for (int i = 0; i < 5; ++i)
        {
            if (roll < weights[i]) return (WeatherKind)i;
            roll -= weights[i];
        }
        return WeatherKind::Clear;
    }
}

void Game::EnsureMissionAssets(int provinceIndex)
{
    const std::string city = CityFile(provinceIndex);
    const std::string cityPack = city.substr(0, city.rfind('.')); // "city/p05"
    const char* packs[2] = { "world", cityPack.c_str() };
    Splash::WaitForPacks(packs, 2);
    if (worldModelsLoaded) return;
    worldModelsLoaded = true;
    LoadVehicleModels(environment.VehicleShader());  // байхгүй бол унаанууд кодоор угсарсан хэлбэрээрээ
    LoadSceneryModels(environment.VehicleShader());  // assets/trees, pooshig: ойрын мод, торх (байхгүй бол кодоор)
    bulletHoles.Load();
    WebReleaseLoadedAssets(true);                    // хөтөч: ачаалсан файлуудыг санах ойгоос чөлөөлнө
}

void Game::PlaceHelicopterOnRoof()
{
    const Vector3 at = player.Position();
    int heli = -1;
    for (int i = 0; i < garage.Count(); ++i)
    {
        if (IsHelicopter(garage.At(i).type) && !garage.At(i).wrecked && (heli < 0 || HorizontalDistance(garage.At(i).position, at) <
                                                                                     HorizontalDistance(garage.At(heli).position, at)))
        {
            heli = i;
        }
    }
    // Тоглогчоос 25-200 м-т, газраас 8 м-ээс өндөр, 10 м-ийн хүрээндээ хавтгай дээвэр
    Vector3 best = { 0.0f, 0.0f, 0.0f };
    float bestDistance = 1.0e9f;
    for (float x = at.x - 200.0f; x <= at.x + 200.0f; x += 2.0f)
    {
        for (float z = at.z - 200.0f; z <= at.z + 200.0f; z += 2.0f)
        {
            const float distance = HorizontalDistance({ x, 0.0f, z }, at);
            if (distance < 25.0f || distance > 200.0f || distance > bestDistance) continue;
            const float roof = world.SurfaceHeightAt(x, z, 1.0e5f);
            if (roof - world.GroundHeight(x, z) < 8.0f) continue;
            bool flat = true;
            for (Vector2 d : { Vector2{ 5.0f, 0.0f }, Vector2{ -5.0f, 0.0f }, Vector2{ 0.0f, 5.0f }, Vector2{ 0.0f, -5.0f } })
            {
                flat = flat && std::fabs(world.SurfaceHeightAt(x + d.x, z + d.y, roof + 0.6f) - roof) < 0.5f;
            }
            if (!flat) continue;
            best = { x, roof, z };
            bestDistance = distance;
        }
    }
    if (heli < 0 || bestDistance > 1.0e8f)
    {
        TraceLog(LOG_WARNING, "TEST: no helicopter (%d) or tall roof near (%.0f, %.0f)", heli, at.x, at.z);
        return;
    }
    garage.Place(heli, best, 0.0f);
    garage.Mount(heli);
    TraceLog(LOG_INFO, "TEST: helicopter %d on the roof at (%.0f, %.1f, %.0f), %.0f m from the team", heli, best.x, best.y, best.z, bestDistance);
}

void Game::StartMission(int index, StageSave* stageOverride)
{
    EnsureMissionAssets(index);
    const double startTime = GetTime();
    provinceIndex = index;
    params = MissionFor(index);
    ShopSync(progress);       // байнгын сайжруулалт: серверийнх
    // Зэрэг: тоглогчийн хохирол, амь; зомбины хүч, ухаан (хамтын тоглолтод хостын зэргээр)
    {
        const int own = options.rank > 0 ? options.rank : Account::Rank(); // (--rank: туршилт)
        const int hostRank = Account::CurrentRoomRole() == Account::RoomRole::Guest ? Account::RoomHostRank() : -1;
        zombieRank = hostRank > 0 ? hostRank : own;
        SetRankDamageBonus(RankBonus(own));
        params.healthScale *= ZombieRankScale(zombieRank);
        params.zombieDamage *= ZombieRankScale(zombieRank);
        horde.SetSmartLevel(zombieRank);
        TraceLog(LOG_INFO, "RANK: player %d (x%.2f), zombies %d (x%.2f)", own, RankBonus(own), zombieRank, ZombieRankScale(zombieRank));
    }
    progress.coins = 0;       // тоглолтын зоос шинээр
    ammoReserve = kStartAmmo;

    // Талбарын хязгаар: энэ аймгийн хилийн хэлбэр. Тоглогч хилээс хамгийн хол дотоод цэгт (0, 0) эхэлнэ.
    // Улаанбаатарын нутаг томсгосон (жинхэнэ хэмжээтэй нисэх буудал багтана).
    const float radius = (config.worldHalfSize - 8.0f) * (index == kUlaanbaatarProvince ? kUlaanbaatarMapScale : 1.0f);
    world.SetBoundary(MakeMissionShape(index, radius));

    // Энэ үеийн суурин, отрууд: аймаг бүрд байшингууд, зохион байгуулалт нь өөр.
    world.BuildSettlements(index);
    if (world.CityActive())
    {
        // Аймгийн жинхэнэ төв: заставыг төвлөсөн 5.2 x 5.2 км дөрвөлжин
        const float edge = kCityHalfExtent;
        Shape square;
        square.outline = { { -edge, -edge }, { edge, -edge }, { edge, edge }, { -edge, edge } };
        world.SetBoundary(square);
    }
    missionKills = 0;
    myStats = MatchStats{};
    for (OtherStats& other : otherStats) other = OtherStats{};
    lastHitShot = -1;
    inTown = false;
    medKitKills = 0;
    lastReward = 0;
    helpedHost = false;

    player.Reset((config.playerBaseHealth + kHealthPerLevel * (float)progress.healthLevel) *
                 RankBonus(options.rank > 0 ? options.rank : Account::Rank()));
    if (world.CityActive())
    {
        if (index == kUlaanbaatarProvince) player.Teleport({ 0.0f, 0.0f, -14.0f }); // Сүхбаатарын хөшөөний урд
    }

    // Баг: 1, 2-р гишүүн дайчин, 3-р гишүүн мэргэн буудагч. Тоглогч 1-р гишүүнээр эхэлнэ.
    for (int member = 0; member < kTeamSize; ++member)
    {
        // 2-р дайчин (F2) үрлэн бууны оронд пуужин харвагчтай.
        arsenals[member].Configure(progress.weapon, IsSniperMember(member) ? Loadout::Sniper
                                                    : member == 1 ? Loadout::Heavy : Loadout::Fighter);
        arsenals[member].SetReserve(&ammoReserve);
    }
    arsenal.SetReserve(&ammoReserve);
    activeMember = 0;
    dayClock = 0.08f * kDayLength; // аймаг бүр өглөөгөөр эхэлнэ
    wasNight = false;
    environment.SetWeather(PickWeather(index, options.weather), true);
    environment.SetDryness(ProvinceDryness(index));
    world.SetLushness(1.0f - ProvinceDryness(index)); // (Хангай: ногоон өвс, олон цэцэг)
    environment.SetMountainScale(ProvinceMountains(index));
    TraceLog(LOG_INFO, "MISSION: start setup %.2f s (graphics %d)", GetTime() - startTime, environment.Quality());
    if (WebHeapMegabytes() > 0) TraceLog(LOG_INFO, "MEMORY: heap %d MB after mission setup", WebHeapMegabytes());
    perfTime = -3.0f; // эхний секундүүдэд газар ачаалагддаг тул хэмжихгүй
    perfFrames = 0;
    environment.SetTimeOfDay(dayClock / kDayLength);
    aimToggled = false;
    progress.firstPerson = true; // даалгавар бүр 1-р этгээдээр (зөвхөн зэвсэг харагдана) эхэлнэ; V-ээр 3-р этгээд рүү шилжинэ
    for (bool& mark : holdMark) mark = false;
    arsenal = arsenals[0];
    if (const char* skin = std::getenv("ZM_SKIN")) // туршилт: 1-р дайчны дүр
    {
        progress.leaderSkin = std::clamp(std::atoi(skin), 0, kLeaderSkinCount - 1);
    }
    player.SetLook(TeamMemberLook(0, progress.leaderSkin));
    grenades.Clear();
    horde.Clear();
    horde.SetSpeedMultiplier(1.0f); // (UpdateMission устгасан тоогоор өсгөнө)
    lastStageKills = 0;
    tracers.Clear();
    particles.Clear();
    bulletHoles.Clear();
    fullMap.Close();
    barrels.Spawn(world, index); // аймаг бүрт өөр байрлалд
    medKits.Clear();
    events.Clear();
    eventTimer = 70.0f;
    rescueSoldiers.clear();
    world.Stream(player.Position(), true); // эхлэх цэгийн орчмын газрыг бүгдийг нь нэг дор бэлтгэнэ
    world.CloseAllDoors();
    SpawnVehicles();
    ResetSquad(progress.soldiers);
    camera.Snap(player.Position());
    WarmUpRendering();

    // Даалгаврууд: хадгалагдсан явцаас үргэлжилнэ. Аль хэдийн чөлөөлсөн аймгийг дахин тоглоход шинээр эхэлнэ.
    StageSave& stageSave = stageOverride ? *stageOverride : progress.stages[(size_t)index];
    if (progress.liberated[index] && !stageOverride)
    {
        stageSave = StageSave{};
    }
    if (options.quotaSmall >= 0)
    {
        mission.SetQuota(options.quotaSmall, std::max(0, options.quotaBig)); // туршилт
    }
    mission.SetBriefing(!options.screenshotPath || options.briefing);
    mission.Start(index, params, world, stageSave);
    SpawnBears();
    navigator.Clear();
    SetMapNavigator(&navigator);
    if (options.hasWaypoint) navigator.SetTarget(world, player.Position(), { options.waypointX, options.waypointZ });
    journalOpen = false;
    shopOpen = false;

    LockCursor(); // хулганыг цонхонд түгжиж, камерт ашиглана
    state = GameState::Playing;
    if (Account::CurrentRoomRole() == Account::RoomRole::Host && !stageOverride)
    {
        TraceLog(LOG_INFO, "STEP: host_start province %d (%s), room code %s", index + 1,
                 Account::RoomPvp() ? "open for battles" : "friends only", Account::RoomCode().c_str());
    }
}

void Game::SpawnBears()
{
    if (horde.IsPuppet()) return;
    const int kBears = 50;
    const int townBears = kBears / 10;
    const float half = world.HalfSize() - 60.0f;
    const Vector3 start = player.Position();
    auto random = [](float low, float high) { return low + (high - low) * (float)GetRandomValue(0, 10000) / 10000.0f; };
    // Суурин газар: байшинтай 40 м нүднүүд (хотын өгөгдөлтэй аймаг), эс бөгөөс зохиомол аймгийн төвийн гудамжнууд
    const float kCell = 40.0f;
    auto key = [&](float x, float z) { return ((long long)std::floor(x / kCell) << 32) ^ (long long)(unsigned)(int)std::floor(z / kCell); };
    std::unordered_map<long long, Vector2> built;
    if (world.CityActive())
    {
        for (const CityBuilding& building : CurrentCity().buildings)
        {
            if (!building.outline.empty()) built.emplace(key(building.outline[0].x, building.outline[0].y), building.outline[0]);
        }
    }
    std::vector<Vector2> spots;
    for (const auto& entry : built) spots.push_back(entry.second);
    auto settled = [&](float x, float z, int ring) {
        if (built.empty()) return InTown(x, z);
        for (int dz = -ring; dz <= ring; ++dz)
        {
            for (int dx = -ring; dx <= ring; ++dx)
            {
                if (built.count(key(x + (float)dx * kCell, z + (float)dz * kCell))) return true;
            }
        }
        return false;
    };
    int placed = 0;
    for (int attempt = 0; attempt < 8000 && placed < kBears; ++attempt)
    {
        const bool town = placed < townBears;
        float x = random(-half, half), z = random(-half, half);
        if (town)
        {
            if (spots.empty())
            {
                x = random(kTownStreets[0], kTownStreets[4]);
                z = random(kTownRows[0], kTownRows[4]);
            }
            else
            {
                // Санамсаргүй байшингийн дэргэд (гудамж, хашаанд)
                const Vector2 near = spots[(size_t)GetRandomValue(0, (int)spots.size() - 1)];
                const float angle = random(0.0f, 2.0f * PI), r = random(10.0f, 30.0f);
                x = near.x + std::sin(angle) * r;
                z = near.y + std::cos(angle) * r;
            }
        }
        else if (settled(x, z, 2)) continue; // хээр тал: байшингаас 80 м-ээс хол
        if (std::fabs(x) > half || std::fabs(z) > half) continue;
        if (std::hypot(x - start.x, z - start.z) < 150.0f) continue; // заставын дэргэд биш
        if (world.WaterDepth(x, z) > 0.1f || world.InteriorAt(x, z) >= 0) continue;
        const float ground = world.GroundHeight(x, z);
        if (world.SurfaceHeightAt(x, z, ground + 3.0f) > ground + 0.3f) continue; // байшин, саад дээр биш
        horde.SpawnBear({ x, ground, z }, params);
        ++placed;
    }
    TraceLog(LOG_INFO, "BEARS: %d placed (%d in settlements)", placed, std::min(placed, townBears));
}

void Game::ResetSquad(int recruits)
{
    squad.Reset(recruits, player.Position(), world);
    teamVehicle = -1;
    garage.SetEscort(-1);

    const Vector3 origin = player.Position();
    for (int member = 0; member < kTeamSize; ++member)
    {
        if (member == activeMember)
        {
            continue;
        }
        // Удирдаж буй гишүүний ард, хоёр талд
        Vector3 position = { origin.x + (member == kSniperMember ? 5.5f : -5.5f), origin.y, origin.z - 4.0f };
        world.ResolveHorizontal(position, config.playerRadius, config.playerHeight, 0.0f);
        position.y = world.GroundHeight(position.x, position.z);
        squad.AddMember(member, position, player.Facing(), player.MaxHealth(), player.MaxHealth());
    }
}

bool Game::SwitchMember(int target, bool leaveDead)
{
    if (player.IsDowned() && !leaveDead) return false; // унасан: босгохыг хүлээнэ
    if (target == activeMember || target < 0 || target >= kTeamSize)
    {
        return false;
    }
    const int index = squad.FindMember(target);
    if (index < 0 || !squad.All()[(size_t)index].alive || squad.All()[(size_t)index].downed)
    {
        return false; // тэр гишүүн үхсэн
    }
    // Хоёр хүний унаа: жолооч ба буудагч суудлаа солино (унаа зогсохгүй).
    int toGunner = -1, toDriver = -1;
    if (!leaveDead && garage.IsDriving() && index == carGunner && squad.All()[(size_t)index].riding == garage.Driven())
    {
        toGunner = garage.Driven(); // тоглогч буудагч болж, гишүүн жолоодно
    }
    else if (!leaveDead && gunnerVehicle >= 0 && index == carDriver)
    {
        toDriver = gunnerVehicle;   // тоглогч жолоогоо буцааж авна
    }
    else if (gunnerVehicle >= 0)
    {
        if (!leaveDead)
        {
            return false; // унаанаас буусны дараа л өөр гишүүн рүү шилжинэ
        }
        LeaveGunnerSeat();
    }
    else if (garage.IsDriving())
    {
        if (!leaveDead)
        {
            return false; // унаанаас буусны дараа л шилжинэ
        }
        garage.Dismount();
        player.StopRiding(player.Position());
    }
    else if (heliPassenger >= 0)
    {
        if (!leaveDead) return false;
        LeaveHelicopterCrew(false);
    }

    // Тоглогчийн бие ба AI гишүүний бие байр, амь, дугаараа солилцоно.
    Soldier& body = squad.All()[(size_t)index];
    const Vector3 oldPosition = player.Position();
    const float oldFacing = player.Facing();
    const float oldHealth = player.Health(), oldMaxHealth = player.MaxHealth();

    arsenals[activeMember] = arsenal;
    player.Assume(body.mover.position, body.mover.facing, body.health, body.maxHealth);

    body.mover.position = oldPosition;
    body.mover.facing = oldFacing;
    body.health = leaveDead ? 0.0f : oldHealth;
    body.maxHealth = oldMaxHealth;
    body.alive = !leaveDead;
    body.deathTimer = 0.0f;
    body.member = activeMember;
    body.routeFrom = body.routeTo = -2;
    body.stuckTimer = 0.0f;
    body.bestDistance = 0.0f;
    body.moving = false;
    body.riding = -1;
    body.boarding = false;
    body.seatStyle = 0;
    // "Энд бай" тэмдэгтэй гишүүнийг орхивол тэр яг энэ байрнаасаа байлдана; удирдлагаа авсан гишүүн чөлөөтэй.
    body.holding = holdMark[activeMember] && !leaveDead;
    body.holdPoint = oldPosition;
    holdMark[activeMember] = false;
    holdMark[target] = false;

    activeMember = target;
    aimToggled = false; // шинэ гишүүн онилоогүй байдлаар эхэлнэ
    // Элсүүлсэн цэргүүд шинэ удирдагчийн эргэн тойронд шууд байр сонгоно (түүнийг хамгаална).
    for (Soldier& soldier : squad.All())
    {
        if (soldier.member < 0) soldier.guardTimer = 0.0f;
    }
    arsenal = arsenals[target];
    player.SetLook(TeamMemberLook(target, progress.leaderSkin));
    player.SetHeld(HeldFor(arsenal.Current()));

    if (toGunner >= 0)
    {
        // Хуучин бие (одоо AI) жолоочийн суудалд, тоглогч буудагчийн суудалд
        garage.Dismount();
        gunnerVehicle = toGunner;
        carDriver = index;
        carGunner = -1;
        body.riding = toGunner;
        driverStuck = driverReverse = 0.0f;
        SetNotice(std::string(TeamMemberName(body.member)) + " жолоодож байна — та буудна. Буцааж солих: Tab", 3.0f);
        Audio::Announce(TextFormat("member_drives_%d", std::clamp(body.member, 0, 2)));
    }
    else if (toDriver >= 0)
    {
        gunnerVehicle = -1;
        carDriver = -1;
        garage.SetEscort(-1);
        garage.SetEscortInput(0.0f, 0.0f);
        garage.Mount(toDriver);
        carGunner = index;
        body.riding = toDriver;
        SetNotice("Та жолоодож байна — " + std::string(TeamMemberName(body.member)) + " буудна", 2.5f);
        Audio::Announce(TextFormat("you_drive_%d", std::clamp(body.member, 0, 2)));
    }
    return true;
}

namespace
{
    constexpr int kTutorialSteps = 5;
    constexpr float kTutorialStepTime = 25.0f; // хийгээгүй ч энэ хугацааны дараа дараагийн алхам
}

const char* Game::TutorialText() const
{
    const bool touch = InTouchMode();
    switch (progress.tutorial)
    {
    case 0: return touch ? "Зүүн талын жойстикоор хөдөлнө" : "WASD — хөдлөх,  Shift — гүйх";
    case 1: return touch ? "ГАЛ товчийг дарж зомби руу буудна" : "Хулганы зүүн товч — буудах,  баруун — онилох";
    case 2: return touch ? "Зүүн дээд хөргийг товшиж өөр дайчин руу шилжинэ" : "Tab — өөр дайчин руу шилжих";
    case 3: return touch ? "Унаанд ойртоод дугуй товчоор сууна" : "Унааны дэргэд F — суух / буух";
    case 4: return touch ? "Газрын зургийг (баруун доод) товшиж даалгавар руу очно" : "M — газрын зураг: шар тэмдэг бол даалгавар";
    default: return nullptr;
    }
}

void Game::UpdateTutorial(float dt)
{
    if (progress.tutorial >= kTutorialSteps || options.screenshotPath || coopGuest) return;
    if (tutorialTimer <= 0.0f)
    {
        // Алхмын эхлэл
        tutorialFrom = player.Position();
        tutorialShots = localShots;
        tutorialMember = activeMember;
    }
    tutorialTimer += dt;
    bool done = tutorialTimer > kTutorialStepTime;
    switch (progress.tutorial)
    {
    case 0: done = done || HorizontalDistance(player.Position(), tutorialFrom) > 6.0f; break;
    case 1: done = done || (uint8_t)(localShots - tutorialShots) >= 3; break;
    case 2: done = done || activeMember != tutorialMember; break;
    case 3: done = done || garage.IsDriving() || gunnerVehicle >= 0; break;
    case 4: done = done || tutorialMapSeen; break;
    default: break;
    }
    if (!done || tutorialTimer < 1.5f) return; // (алхам бүр дор хаяж 1.5 секунд харагдана)
    ++progress.tutorial;
    tutorialTimer = 0.0f;
    if (progress.tutorial >= kTutorialSteps)
    {
        progress.tutorial = kTutorialDone;
        SetNotice("ЗААВАР ДУУСЛАА — АМЖИЛТ!", 2.5f);
    }
    Save();
}

namespace
{
    constexpr int kEventHorde = 2, kEventSurvivor = 3, kEventAirdrop = 0, kEventCrash = 1;
}

bool Game::EventSpot(float minDistance, float maxDistance, Vector3& spot) const
{
    // Тоглогчийн харж буй (эсвэл явж буй) зүгт, хилийн дотор, барилгын гадна
    const float base = garage.IsDriving() ? garage.At(garage.Driven()).heading : camera.Yaw();
    for (int attempt = 0; attempt < 12; ++attempt)
    {
        const float angle = base + (float)GetRandomValue(-45, 45) * DEG2RAD;
        const float distance = minDistance + (maxDistance - minDistance) * (float)GetRandomValue(0, 100) / 100.0f;
        const Vector3 p = { player.Position().x + std::sin(angle) * distance, 0.0f, player.Position().z + std::cos(angle) * distance };
        if (!world.InsideBoundary(p.x, p.z) || world.InteriorAt(p.x, p.z) >= 0) continue;
        spot = { p.x, world.GroundHeight(p.x, p.z), p.z };
        return true;
    }
    return false;
}

void Game::ShowWorldEvent(int kind, Vector3 position)
{
    (void)position;
    switch (kind)
    {
    case kEventAirdrop: SetNotice("НИСЭХ ОНГОЦ АЧАА ХАЯЛАА! — сум, гранат, эм (ногоон утаа)", 4.0f); Audio::Announce("airdrop"); break;
    case kEventCrash: SetNotice("СҮЙРСЭН МАШИН урд талд — ачааг нь ав!", 4.0f); Audio::Announce("crash"); break;
    case kEventHorde: SetNotice("УРД ЗОМБИЙН БӨӨГНӨРӨЛ! — болгоомжтой", 4.0f); Audio::Announce("horde"); break;
    case kEventSurvivor: SetNotice("АВРАХ ХҮН БАЙНА! — газрын зураг дээрх тэмдэг рүү оч", 4.0f); Audio::Announce("survivor"); break;
    default: break;
    }
}

bool Game::StartWorldEvent(int kind)
{
    Vector3 spot = {};
    if (kind == kEventCrash)
    {
        // Урд байгаа, хэн ч суугаагүй, эвдрээгүй унааг сүйрүүлнэ (гал, утаа), дэргэд нь ачаа
        int best = -1;
        float bestDistance = 260.0f;
        for (int i = 0; i < garage.Count(); ++i)
        {
            const Vehicle& v = garage.At(i);
            if (v.wrecked || v.occupied || v.remote || i == garage.Driven() || i == garage.Escort() || i == gunnerVehicle ||
                v.type == VehicleType::Horse) continue;
            const float d = HorizontalDistance(v.position, player.Position());
            if (d > 90.0f && d < bestDistance)
            {
                bestDistance = d;
                best = i;
            }
        }
        if (best < 0) return false;
        garage.Damage(best, 1e6f);
        const Vehicle& v = garage.At(best);
        spot = HumanoidLocalToWorld(v.position, v.heading, { SpecFor(v.type).radius + 1.8f, 0.0f, 0.0f });
        spot.y = world.GroundHeight(spot.x, spot.z);
        const int id = nextEventId++;
        events.AddCrate((uint16_t)id, spot, 0.0f);
        for (int k = 0; k < 6; ++k)
        {
            const float a = (float)k * 1.05f;
            horde.Spawn(ZombieType::Walker, { spot.x + std::sin(a) * 9.0f, spot.y, spot.z + std::cos(a) * 9.0f }, params, 0, false);
        }
        if (AnyGuest() && net.Connected()) net.SendWorldEvent(kind, id, spot, 0.0f);
    }
    else
    {
        if (!EventSpot(140.0f, garage.IsDriving() ? 320.0f : 240.0f, spot)) return false;
        if (kind == kEventAirdrop)
        {
            const int id = nextEventId++;
            events.AddCrate((uint16_t)id, spot, 70.0f); // (нисдэг тэрэг ирж буулгана: WorldEvents)
            if (AnyGuest() && net.Connected()) net.SendWorldEvent(kind, id, spot, 70.0f);
        }
        else if (kind == kEventHorde)
        {
            const int count = GetRandomValue(14, 18);
            for (int k = 0; k < count; ++k)
            {
                const float a = (float)GetRandomValue(0, 359) * DEG2RAD, r = (float)GetRandomValue(2, 14);
                Vector3 p = { spot.x + std::sin(a) * r, 0.0f, spot.z + std::cos(a) * r };
                p.y = world.GroundHeight(p.x, p.z);
                horde.Spawn(ZombieType::Walker, p, params, 0, false);
            }
            events.AddMarker(spot, 120.0f);
            if (AnyGuest() && net.Connected()) net.SendWorldEvent(kind, 0, spot, 0.0f);
        }
        else if (kind == kEventSurvivor)
        {
            squad.Add(spot, 0.0f);
            Soldier& survivor = squad.All().back();
            survivor.waitingRescue = true;
            survivor.holdPoint = spot;
            rescueSoldiers.push_back(squad.Total() - 1);
            for (int k = 0; k < 8; ++k)
            {
                const float a = (float)k * 0.785f;
                Vector3 p = { spot.x + std::sin(a) * 16.0f, 0.0f, spot.z + std::cos(a) * 16.0f };
                p.y = world.GroundHeight(p.x, p.z);
                horde.Spawn(ZombieType::Walker, p, params, 0, true);
            }
            events.AddMarker(spot, 180.0f);
            if (AnyGuest() && net.Connected()) net.SendWorldEvent(kind, 0, spot, 0.0f);
        }
    }
    ShowWorldEvent(kind, spot);
    TraceLog(LOG_INFO, "EVENT: kind %d at %.0f, %.0f", kind, spot.x, spot.z);
    return true;
}

void Game::UpdateDowned(float dt)
{
    player.UpdateDowned(dt);
    if (player.IsDowned() && garage.IsDriving())
    {
        garage.Dismount(); // (унаан дээр унахгүй ч хамгаалалт)
        player.StopRiding(player.Position());
    }
    // AI нөхөд: унасан тоглогч руу гүйж очиж босгоно (хост тооцно; зочны тоглогчийг ч)
    if (!coopGuest)
    {
        int guestsDown = 0;
        for (int i = 0; i < Net::kMaxGuests; ++i)
        {
            const RemoteFigure& figure = guests[i].figure;
            if (guests[i].active && figure.alive && (figure.flags & Net::kDowned)) guestsDown |= 1 << i;
        }
        squad.SetLeadersDowned(player.IsDowned(), guestsDown);
        if (squad.TakeHostRevived())
        {
            player.Revive(0.3f);
            SetNotice("НӨХӨР ЧИНЬ БОСГОЛОО!", 2.0f);
        }
        for (int i = 0; i < Net::kMaxGuests; ++i)
        {
            if (!squad.TakeGuestRevived(i) || !net.SlotConnected(i)) continue;
            net.To(i);
            net.SendRevive(i + 1);
            guests[i].ResetHealthCheck(); // босгосон: давхар тооцоо дараагийн мэдээгээр
            guests[i].forcedDown = false;
        }
    }
    // Тоглогч унасан цэрэг (багийн гишүүн, аврах хүн) рүү очиж дэргэд нь 3 секунд зогсвол босгоно
    soldierReviveTarget = -1;
    if (!coopGuest && player.IsAlive() && !player.IsDowned() && !garage.IsDriving())
    {
        float nearest = 2.4f;
        for (int i = 0; i < squad.Total(); ++i)
        {
            const Soldier& s = squad.All()[(size_t)i];
            if (!s.alive || !s.downed || s.guestTeam) continue;
            const float d = HorizontalDistance(player.Position(), s.mover.position);
            if (d < nearest)
            {
                nearest = d;
                soldierReviveTarget = i;
            }
        }
    }
    if (soldierReviveTarget >= 0)
    {
        soldierRevive += dt;
        if (soldierRevive >= 3.0f)
        {
            Soldier& s = squad.All()[(size_t)soldierReviveTarget];
            s.downed = false;
            s.health = s.maxHealth * 0.3f;
            s.reviveProgress = 0.0f;
            soldierRevive = 0.0f;
            soldierReviveTarget = -1;
            ++myStats.revives;
            SetNotice("ЦЭРГИЙГ БОСГОЛОО!", 2.0f);
        }
    }
    else
    {
        soldierRevive = 0.0f;
    }
    // Хүн хүнээ: нөгөө тоглогч унасан бол дэргэд нь 3 секунд зогсвол босгоно
    int downedPlayer = -1;
    if (net.Connected())
    {
        float nearestDown = 2.2f;
        ForEachOtherPlayer([&](const RemoteFigure& other, const std::string&, int who) {
            const float distance = HorizontalDistance(player.Position(), other.position);
            if (other.alive && (other.flags & Net::kDowned) && distance < nearestDown && !IsEnemy(who))
            {
                nearestDown = distance;
                downedPlayer = who;
            }
        });
    }
    if (downedPlayer >= 0 && player.IsAlive() && !player.IsDowned() && !garage.IsDriving())
    {
        humanRevive += dt;
        if (humanRevive >= 3.0f)
        {
            humanRevive = 0.0f;
            ++myStats.revives;
            if (!coopGuest) net.To(downedPlayer - 1);
            net.SendRevive(downedPlayer);
            if (!coopGuest)
            {
                guests[downedPlayer - 1].ResetHealthCheck();
                guests[downedPlayer - 1].forcedDown = false;
            }
            SetNotice("НӨХРӨӨ БОСГОЛОО!", 2.0f);
        }
    }
    else
    {
        humanRevive = 0.0f;
    }
}

void Game::TakeCrate(int id)
{
    if (coopGuest && net.Connected())
    {
        // Зочин: хайрцгийг хост олгоно (хоёулаа зэрэг авбал нэг л хүнд). Хүсэлтийг нэг л удаа.
        if (std::find(requestedCrates.begin(), requestedCrates.end(), id) != requestedCrates.end()) return;
        requestedCrates.push_back(id);
        net.SendCrateTaken(id);
        return;
    }
    if (!events.RemoveCrate((uint16_t)id)) return;
    if (net.Connected() && AnyGuest()) net.SendCrateTaken(id);
    GiveCrateReward();
}

void Game::GiveCrateReward()
{
    // Ачаа: багийн нөөц сум, гранат, амь
    ammoReserve += 300;
    arsenal.AddGrenades(2);
    for (Arsenal& other : arsenals) other.AddGrenades(1);
    player.Heal(player.MaxHealth() * 0.4f);
    Audio::Play(Sfx::Reload, player.Position(), 0.9f);
    SetNotice("АЧАА АВЛАА: +300 сум, +2 гранат, +40% амь", 3.0f);
    Audio::Announce("crate");
}

void Game::UpdateWorldEvents(float dt)
{
    events.Update(dt);
    if (options.eventKind >= 0 && missionFrame == 5 && !coopGuest) StartWorldEvent(options.eventKind); // туршилт
    // Хайрцаг газардлаа: дуунд ойрын зомби сэрнэ (хост)
    for (const Vector3& landed : events.TakeLanded())
    {
        particles.Dust(landed);
        Audio::Play(Sfx::Thud, landed, 1.0f, 0.7f);
        ChatterNearest(VoiceLine::Crate, player.Position());
        if (!coopGuest) horde.AlertAround(landed, 70.0f);
    }
    // Ойртсон хайрцгийг авна
    if (player.IsAlive() && !garage.IsDriving())
    {
        const int crate = events.CrateNear(player.Position(), 2.6f);
        if (crate >= 0) TakeCrate(crate);
    }
    if (coopGuest) return;
    // Аврах хүн: тоглогч (эсвэл зочин) 9 м-т ойртвол багт нэгдэнэ
    for (size_t i = 0; i < rescueSoldiers.size();)
    {
        const int index = rescueSoldiers[i];
        if (index < 0 || index >= squad.Total() || !squad.All()[(size_t)index].alive)
        {
            rescueSoldiers.erase(rescueSoldiers.begin() + (long)i);
            continue;
        }
        Soldier& survivor = squad.All()[(size_t)index];
        if (survivor.downed) { ++i; continue; } // (унасан: эхлээд дэргэд нь очиж босгоно)
        const bool reached = HorizontalDistance(player.Position(), survivor.mover.position) < 9.0f ||
                             GuestNear(survivor.mover.position, 9.0f);
        if (reached)
        {
            survivor.waitingRescue = false;
            progress.coins += 25;
            SetNotice("АВРАГДЛАА! — танай багт нэгдэв (+25 зоос)", 3.0f);
                Audio::Announce("rescued");
            rescueSoldiers.erase(rescueSoldiers.begin() + (long)i);
            continue;
        }
        ++i;
    }
    // Дараагийн үйл явдал
    if (state != GameState::Playing || options.screenshotPath) return;
    eventTimer -= dt;
    if (eventTimer > 0.0f) return;
    eventTimer = (float)GetRandomValue(100, 160);
    const int roll = GetRandomValue(0, 99);
    const int kind = roll < 30 ? kEventHorde : roll < 55 ? kEventAirdrop : roll < 80 ? kEventSurvivor : kEventCrash;
    if (!StartWorldEvent(kind) && kind != kEventAirdrop) StartWorldEvent(kEventAirdrop);
}

void Game::ExploderBlasts()
{
    // Бөөн зомби үхэхдээ дэлбэрнэ: ойрын зомби (гинжин дэлбэрэлт), хүн, торх гэмтэнэ. Зочин: зөвхөн харагдана.
    const float radius = 5.5f, damage = 55.0f;
    for (int round = 0; round < 4; ++round)
    {
        const std::vector<Vector3> blasts = horde.TakeExploderBlasts();
        if (blasts.empty()) break;
        for (const Vector3& blast : blasts)
        {
            particles.Explosion(blast);
            particles.Blood(blast, { 0.0f, 1.0f, 0.0f }, 24);
            Audio::Play(Sfx::Explosion, blast, 0.7f, 1.25f);
            if (coopGuest) continue;
            horde.Explode(blast, radius, 140.0f);
            barrels.Blast(blast, radius);
            const float d = Vector3Distance(Vector3Add(player.Position(), { 0.0f, 1.1f, 0.0f }), blast);
            if (player.IsAlive() && d < radius) player.TakeDamageFrom(damage * (1.0f - d / radius), blast);
            for (int k = 0; k < squad.Total(); ++k)
            {
                const Soldier& soldier = squad.All()[(size_t)k];
                const float ds = Vector3Distance(Vector3Add(soldier.mover.position, { 0.0f, 1.1f, 0.0f }), blast);
                if (soldier.alive && ds < radius) squad.Damage(k, damage * (1.0f - ds / radius), "дэлбэрэгч зомби");
            }
            for (int g = 0; g < Net::kMaxGuests && net.Connected(); ++g)
            {
                if (!guests[g].active || !guests[g].figure.alive) continue;
                const float dg = Vector3Distance(Vector3Add(guests[g].figure.position, { 0.0f, 1.1f, 0.0f }), blast);
                if (dg < radius) DamageGuest(g, damage * (1.0f - dg / radius));
            }
        }
    }
}

void Game::MarkHit(int kind)
{
    // Нэг буудалтад (бөөрөнцөг олон) нэг л дуу: хамгийн "хүчтэй" тэмдгийг үлдээнэ
    const bool fresh = hitMarker < 0.8f;
    if (fresh || kind > hitMarkerKind) hitMarkerKind = kind;
    if (lastHitShot != myStats.shots)
    {
        lastHitShot = myStats.shots; // (бөөрөнцөг олон онсон ч нэг буудалт)
        ++myStats.hits;
    }
    hitMarker = 1.0f;
}

void Game::UpdateFeedback(float dt)
{
    weaponRaise = std::min(1.0f, weaponRaise + dt / 0.28f);
    hitMarker = std::max(0.0f, hitMarker - dt * 4.0f);
    damageArrow = std::max(0.0f, damageArrow - dt * 0.9f);
    // Цохиулсан: зүг (мэдэгдэж байвал), камер сэгсэрнэ
    if (player.TimeSinceHit() < dt * 1.5f && player.IsAlive())
    {
        Vector3 source = {};
        if (player.HitDirection(source))
        {
            damageFrom = source;
            damageArrow = 1.0f;
        }
        camera.Shake(0.22f);
    }
    // Амь бага: зүрхний цохилт (амь багасах тусам олон)
    const float ratio = player.MaxHealth() > 0.0f ? player.Health() / player.MaxHealth() : 1.0f;
    heartbeatTimer -= dt;
    if (player.IsAlive() && ratio < 0.3f && heartbeatTimer <= 0.0f)
    {
        heartbeatTimer = 0.55f + ratio * 2.0f;
        Audio::Play(Sfx::Heartbeat, camera.Get().position, 0.75f * (1.0f - ratio * 2.0f), 1.0f);
    }
    // Унаа мөргөхөд (бүтэн байдал огцом буурвал) сэгсэрнэ
    const int ride = RideVehicle();
    const float health = ride >= 0 ? garage.At(ride).health : -1.0f;
    if (ride >= 0 && lastDrivenHealth > 0.0f && lastDrivenHealth - health > 4.0f)
    {
        camera.Shake(std::min(0.8f, (lastDrivenHealth - health) / 40.0f));
    }
    lastDrivenHealth = health;
}

void Game::HitVehicle(int index, float damage, Vector3 at, Vector3 direction)
{
    const Vehicle& vehicle = garage.At(index);
    const bool horse = vehicle.type == VehicleType::Horse;
    if (horse) particles.Blood(at, Vector3Negate(direction), 6);
    else particles.Flash(at, Vector3Negate(direction)); // төмөрт тусах оч
    if (vehicle.wrecked) return;
    const float amount = damage * (horse ? 1.5f : 1.0f);
    // Унааг хост тооцдог; зочны жолоодож буйг зочин. Нөгөө талынх бол хохирлыг илгээнэ.
    if (coopGuest)
    {
        if (index == garage.Driven()) garage.Damage(index, amount);
        else net.SendVehicleHit(index, amount);
    }
    else if (vehicle.remote)
    {
        // Жолоодож буй зочин тооцно
        if (net.SlotConnected(vehicle.remoteOwner))
        {
            net.To(vehicle.remoteOwner);
            net.SendVehicleHit(index, amount);
        }
    }
    else
    {
        garage.Damage(index, amount);
    }
}

void Game::UpdateVehicleCombat(float dt)
{
    (void)dt;
    // --- Эвдэрсэн машин дэлбэрнэ (морь биш): ойрын зомби, хүн, торх, унааг гэмтээнэ ---
    if (wreckSeen.size() != (size_t)garage.Count())
    {
        wreckSeen.assign((size_t)garage.Count(), 0);
        for (int i = 0; i < garage.Count(); ++i) wreckSeen[(size_t)i] = garage.At(i).wrecked ? 1 : 0;
    }
    for (int i = 0; i < garage.Count(); ++i)
    {
        const Vehicle& vehicle = garage.At(i);
        if (!vehicle.wrecked)
        {
            wreckSeen[(size_t)i] = 0; // засварласан
            continue;
        }
        if (wreckSeen[(size_t)i]) continue;
        wreckSeen[(size_t)i] = 1;
        if (vehicle.type == VehicleType::Horse) continue;
        const Vector3 blast = Vector3Add(vehicle.position, { 0.0f, 1.0f, 0.0f });
        const float radius = 7.0f;
        particles.Explosion(blast); // (ойрын унаануудыг ч UpdateVehicles гэмтээнэ)
        // (нисдэг тэрэг: суусан хүмүүсийн хохирлыг сүйрэл тооцно — амийн 70% хүртэл; энд хүнд хохирол өгөхгүй)
        const bool heli = IsHelicopter(vehicle.type);
        if (!coopGuest)
        {
            horde.Explode(blast, radius, 140.0f);
            barrels.Blast(blast, radius);
            for (int k = 0; k < squad.Total() && !heli; ++k)
            {
                const Soldier& soldier = squad.All()[(size_t)k];
                const float d = Vector3Distance(soldier.mover.position, vehicle.position);
                if (soldier.alive && d < radius) squad.Damage(k, 70.0f * (1.0f - d / radius), "унааны дэлбэрэлт");
            }
        }
        const float d = Vector3Distance(player.Position(), vehicle.position);
        if (player.IsAlive() && d < radius && !heli) player.TakeDamage(70.0f * (1.0f - d / radius));
    }

    // --- Тулаан: эсрэг багийн хүнийг хурдтай унаагаар дайрвал амийн 30% хасагдана (нэг дайралтанд нэг удаа) ---
    if (!battleActive || !garage.IsDriving()) return;
    const Vehicle& car = garage.At(garage.Driven());
    if (std::fabs(car.speed) < 5.0f) return;
    const double now = GetTime();
    const float reach = SpecFor(car.type).radius + 0.6f;
    auto ram = [&](Vector3 feet, int id, auto&& apply) {
        if (HorizontalDistance(feet, car.position) > reach || std::fabs(feet.y - car.position.y) > 2.5f) return;
        for (const auto& entry : rammedAt)
        {
            if (entry.first == id && now - entry.second < 1.5) return;
        }
        rammedAt.erase(std::remove_if(rammedAt.begin(), rammedAt.end(), [&](const std::pair<int, double>& e) { return e.first == id; }),
                       rammedAt.end());
        rammedAt.push_back({ id, now });
        apply();
        particles.Blood(Vector3Add(feet, { 0.0f, 1.0f, 0.0f }), { std::sin(car.heading), 0.3f, std::cos(car.heading) }, 12);
        Audio::Play(Sfx::Hit, feet, 0.8f);
        TraceLog(LOG_INFO, "BATTLE: rammed %d with a vehicle", id);
    };
    // Сөрөг хохирол = амийн дээд хэмжээний хувь (хүлээн авагч тал өөрийн дээд хэмжээгээр тооцно)
    constexpr float kRamShare = 0.3f;
    if (!coopGuest)
    {
        for (int slot = 0; slot < Net::kMaxGuests; ++slot)
        {
            const RemoteFigure& figure = guests[slot].figure;
            if (!guests[slot].active || !IsEnemy(slot + 1) || !figure.alive || (figure.flags & Net::kRiding)) continue;
            ram(figure.position, kGuestTarget - slot, [&] { if (!battleActive || battleGrace <= 0.0f) DamageGuest(slot, -kRamShare); });
        }
        for (int i = 0; i < squad.Total(); ++i)
        {
            const Soldier& soldier = squad.All()[(size_t)i];
            if (soldier.alive && SoldierTeam(soldier) != OwnTeam() && soldier.member >= 0 && soldier.riding < 0)
            {
                ram(soldier.mover.position, (int)soldier.id, [&] { squad.DamageFraction(i, kRamShare, "унаа мөргөв"); });
            }
        }
    }
    else
    {
        if (hostFigure.alive && IsEnemy(0) && !(hostFigure.flags & Net::kRiding))
        {
            ram(hostFigure.position, (int)Net::kHostPlayer, [&] { net.SendHitHuman(Net::kHostPlayer, -kRamShare); });
        }
        for (int slot = 0; slot < Net::kMaxGuests; ++slot)
        {
            const OtherPlayer& other = otherPlayers[slot];
            if (!other.present || !IsEnemy(slot + 1) || !other.figure.alive || (other.figure.flags & Net::kRiding)) continue;
            const uint32_t id = Net::kGuestPlayerBase + (uint32_t)slot;
            ram(other.figure.position, (int)id, [&] { net.SendHitHuman(id, -kRamShare); });
        }
        for (size_t i = 0; i < hostSoldiers.size() && i < hostSoldierSide.size() && i < guestView.soldiers.size(); ++i)
        {
            const uint16_t id = guestView.soldiers[i].id;
            if (hostSoldierSide[i] == 1 && hostSoldiers[i].alive && hostSoldiers[i].seatStyle == 0 && id != 0)
            {
                ram(hostSoldiers[i].position, (int)id, [&] { net.SendHitHuman(id, -kRamShare); });
            }
        }
    }
}

void Game::TrackSoldierLosses()
{
    if (coopGuest) return; // зочны цэргүүдийг хост тооцож SoldierLost илгээнэ
    int own = 0, guest = 0, lost[Net::kMaxGuests] = {};
    const char* cause = nullptr;
    for (Soldier& soldier : squad.All())
    {
        if (!soldier.bought || soldier.alive || soldier.lossSent) continue;
        soldier.lossSent = true;
        if (soldier.guestTeam)
        {
            ++guest;
            if (soldier.guestOwner >= 0) ++lost[soldier.guestOwner];
        }
        else
        {
            ++own;
            cause = soldier.lastHurtBy;
        }
    }
    for (int i = 0; i < Net::kMaxGuests; ++i)
    {
        if (lost[i] <= 0 || !guests[i].active || !net.SlotConnected(i)) continue;
        net.To(i);
        net.SendSoldierLost(lost[i]);
    }
    if (guest > 0 && battleActive && !skirmish)
    {
        // Тулаан (Gold-той өрөө): сервер зочноос шууд хасна (зочин тасарсан, мэдэгдээгүй байсан ч)
        guestBoughtLost += guest;
        Account::ReportGuestSoldiersLost(guestBoughtLost);
    }
    if (own > 0)
    {
        TraceLog(LOG_INFO, "SQUAD: lost %d Gold soldier(s)", own);
        if (Account::ServerShop()) Account::LoseSoldiers(own);
        else progress.soldiers = std::max(0, progress.soldiers - own);
        if (own == 1 && cause) SetNotice(TextFormat("Gold-оор авсан цэрэг үхлээ (%s) — цэргийн тоо хасагдлаа", cause), 3.5f);
        else SetNotice(own == 1 ? "Gold-оор авсан цэрэг үхлээ — цэргийн тоо хасагдлаа" : "Gold-оор авсан цэргүүд үхлээ — цэргийн тоо хасагдлаа", 2.5f);
    }
}

void Game::LeaveGunnerSeat()
{
    if (gunnerVehicle < 0) return;
    const Vehicle& vehicle = garage.At(gunnerVehicle);
    const float side = SpecFor(vehicle.type).radius + config.playerRadius + 0.3f;
    // Тоглогч баруун талд, жолооч зүүн талд бууна.
    Vector3 exit = HumanoidLocalToWorld(vehicle.position, vehicle.heading, { -side, 0.0f, 0.0f });
    world.ResolveHorizontal(exit, config.playerRadius, config.playerHeight, config.stepHeight);
    exit.y = world.GroundHeight(exit.x, exit.z);
    player.StopRiding(exit);
    std::vector<Soldier>& all = squad.All();
    if (carDriver >= 0 && carDriver < (int)all.size())
    {
        Soldier& driver = all[(size_t)carDriver];
        Vector3 out = HumanoidLocalToWorld(vehicle.position, vehicle.heading, { side, 0.0f, 0.0f });
        world.ResolveHorizontal(out, config.playerRadius, config.playerHeight, 0.0f);
        out.y = world.GroundHeight(out.x, out.z);
        if (driver.riding >= 0) driver.mover.position = out;
        driver.riding = -1;
        driver.boarding = false;
        driver.seatStyle = 0;
        driver.hasRein = false;
    }
    gunnerVehicle = -1;
    carDriver = -1;
    garage.SetEscort(-1);
    garage.SetEscortInput(0.0f, 0.0f);
}

float Game::SteerClear(const Vehicle& vehicle, float wanted, bool& blocked)
{
    // Хурдтай явах тусам хол харна. Зүг бүрт 1.6 м өндрөөс (газрын хотгор, товгорыг дагаж) саад, 6 / 12 м-т гүн ус шалгана.
    const float look = std::clamp(7.0f + std::fabs(vehicle.speed) * 0.9f, 9.0f, 24.0f);
    const Vector3 from = { vehicle.position.x, world.GroundHeight(vehicle.position.x, vehicle.position.z) + 1.6f, vehicle.position.z };
    auto clear = [&](float yaw) {
        const float sx = std::sin(yaw), cz = std::cos(yaw);
        for (float side : { -1.1f, 1.1f }) // машины хоёр хажуу
        {
            const Vector3 start = { from.x + cz * side, from.y, from.z - sx * side };
            const Vector3 end = { start.x + sx * look, world.GroundHeight(start.x + sx * look, start.z + cz * look) + 1.6f, start.z + cz * look };
            const Vector3 dir = Vector3Normalize(Vector3Subtract(end, start));
            if (world.ClipDistance(start, dir, look) < look - 0.5f) return false;
        }
        for (float ahead : { 6.0f, 12.0f })
        {
            if (world.WaterDepth(from.x + sx * ahead, from.z + cz * ahead) > 0.9f) return false;
        }
        return true;
    };
    blocked = false;
    if (clear(wanted)) return wanted;
    // Өмнө нь тойрсон талаа түрүүлж оролдоно (баруун зүүн хооронд савлахгүй)
    for (int step = 1; step <= 6; ++step)
    {
        for (float sign : { armorAvoid, -armorAvoid })
        {
            const float yaw = wanted + sign * 0.3f * (float)step;
            if (clear(yaw))
            {
                armorAvoid = sign;
                return yaw;
            }
        }
    }
    blocked = true;
    return wanted;
}

void Game::DriveForGunner(float dt)
{
    const Vehicle& vehicle = garage.At(gunnerVehicle);
    // Зорилго: хамгийн ойрын даалгаврын тэмдэг. Байхгүй бол зогсоно (тоглогч буудна).
    std::vector<Vector3> markers;
    mission.Markers(markers);
    float best = 1e9f;
    Vector3 goal = vehicle.position;
    for (const Vector3& marker : markers)
    {
        const float d = HorizontalDistance(marker, vehicle.position);
        if (d < best)
        {
            best = d;
            goal = marker;
        }
    }
    // Хуягт машин: зомбинууд байвал хэзээ ч зогсохгүй. Хамгийн олон зомбитой бөөгнөрлийг сонгож урдаас нь давшина
    // (зомби урд талд: пулемётын ±kArmorTraverse хүрээнд), дундуур нь гарч цааш явна, дараа нь эргэж ирнэ.
    // Аварга зомби дунд байвал хажуугаар нь өнгөрнө (мөргөхөд машин эвдэрнэ). Зомбигүй бол даалгаврын тэмдэг рүү.
    bool hunting = false;
    if (vehicle.type == VehicleType::Armored)
    {
        armorThink -= dt;
        if (armorThink <= 0.0f)
        {
            armorThink = 0.3f;
            // 12 м нүдээр бөөгнөрлийг тоолно: олон, ойр, урд талдаа байх тусам сайн
            struct Cell { int count = 0; bool boss = false; Vector3 sum = { 0.0f, 0.0f, 0.0f }; };
            std::unordered_map<long long, Cell> cells;
            for (int i = 0; i < horde.Count(); ++i)
            {
                const Zombie& zombie = horde.At(i);
                if (!zombie.IsAlive() || zombie.IsBear()) continue;
                const Vector3 p = zombie.mover.position;
                if (HorizontalDistance(p, vehicle.position) > 140.0f) continue;
                const long long key = ((long long)std::floor(p.x / 12.0f) << 32) ^ (long long)(unsigned)(int)std::floor(p.z / 12.0f);
                Cell& cell = cells[key];
                ++cell.count;
                cell.boss = cell.boss || zombie.boss;
                cell.sum = Vector3Add(cell.sum, p);
            }
            float bestScore = 0.0f;
            armorHasTarget = false;
            for (const auto& entry : cells)
            {
                const Cell& cell = entry.second;
                const Vector3 center = Vector3Scale(cell.sum, 1.0f / (float)cell.count);
                const float d = HorizontalDistance(center, vehicle.position);
                const float off = std::fabs(std::remainder(std::atan2(center.x - vehicle.position.x, center.z - vehicle.position.z) -
                                                           vehicle.heading, 2.0f * PI));
                float score = (float)cell.count / (1.0f + d / 35.0f) * (off < kArmorTraverse ? 1.5f : 1.0f);
                // Одоогийн байгаа ойр бол түүнийгээ барина (байнга солихгүй)
                if (HorizontalDistance(center, armorTarget) < 15.0f) score *= 1.4f;
                if (score > bestScore)
                {
                    bestScore = score;
                    armorTarget = center;
                    armorBoss = cell.boss;
                    armorHasTarget = true;
                }
            }
        }
        if (armorHasTarget)
        {
            hunting = true;
            const float d = HorizontalDistance(armorTarget, vehicle.position);
            const float off = std::remainder(std::atan2(armorTarget.x - vehicle.position.x, armorTarget.z - vehicle.position.z) - vehicle.heading,
                                             2.0f * PI);
            if (armorPass)
            {
                // Дундуур нь гарсан: шулуун цааш, хангалттай холдвол эргэж ирнэ
                if (d > 32.0f) armorPass = false;
                goal = { vehicle.position.x + std::sin(vehicle.heading) * 20.0f, vehicle.position.y,
                         vehicle.position.z + std::cos(vehicle.heading) * 20.0f };
            }
            else
            {
                if (d < 6.0f || (d < 16.0f && std::fabs(off) > 1.6f)) armorPass = true;
                goal = armorTarget;
                if (armorBoss)
                {
                    // Аварга: 9 м хажуугаар нь өнгөрнө
                    const float ax = armorTarget.x - vehicle.position.x, az = armorTarget.z - vehicle.position.z;
                    const float length = std::max(0.1f, std::sqrt(ax * ax + az * az));
                    goal = { armorTarget.x + az / length * 9.0f, armorTarget.y, armorTarget.z - ax / length * 9.0f };
                }
            }
        }
        else armorPass = false;
    }
    const float arrive = 18.0f;
    const float dx = goal.x - vehicle.position.x, dz = goal.z - vehicle.position.z;
    const float distance = std::sqrt(dx * dx + dz * dz);
    bool blocked = false;
    const float wanted = distance > 1.0f ? SteerClear(vehicle, std::atan2(dx, dz), blocked) : vehicle.heading;
    const float turn = std::remainder(wanted - vehicle.heading, 2.0f * PI);
    float throttle = 0.0f, steer = std::clamp(-turn * 2.5f, -1.0f, 1.0f);
    if (hunting)
    {
        // Хол бол бүтэн хурд, ойртоход буудагч онох хурдтай, сүүлийн 15 м-т мөргөнө; эргэлтэнд хурдаа хасна (зогсохгүй)
        const float d = HorizontalDistance(armorTarget, vehicle.position);
        throttle = armorPass ? 0.8f : d > 45.0f ? 1.0f : d > 15.0f ? 0.65f : armorBoss ? 0.6f : 1.0f;
        if (std::fabs(turn) > 0.9f && vehicle.speed > 8.0f) throttle = 0.15f;
        else if (std::fabs(turn) > 0.5f && vehicle.speed > 13.0f) throttle = 0.3f;
    }
    else if (distance > arrive) throttle = distance > 40.0f ? 0.8f : 0.45f;
    else if (vehicle.speed > 1.0f) throttle = -1.0f; // хүрлээ: зогсоно
    else steer = 0.0f;
    if (!hunting && std::fabs(turn) > 1.2f && vehicle.speed > 5.0f) throttle = 0.0f;
    if (blocked && throttle > 0.0f && vehicle.speed > 4.0f) throttle = -0.6f; // урд бүх зүг хаалттай: тоормос

    // Гацвал (хана, мод) хэсэг ухарч, эсрэг тийш эргэнэ.
    driverStuck = throttle > 0.0f && std::fabs(vehicle.speed) < 1.0f ? driverStuck + dt : 0.0f;
    if (driverStuck > 2.0f)
    {
        driverStuck = 0.0f;
        driverReverse = 1.4f;
    }
    if (driverReverse > 0.0f)
    {
        driverReverse -= dt;
        throttle = -0.8f;
        steer = -steer;
    }
    garage.SetEscort(gunnerVehicle);
    garage.SetEscortInput(throttle, steer);
}

HeldItem Game::HeldFor(WeaponType type) const
{
    switch (type)
    {
    case WeaponType::Sniper: return HeldItem::Sniper;
    case WeaponType::Launcher: return HeldItem::Launcher;
    case WeaponType::Knife: return HeldItem::Knife;
    case WeaponType::Pistol: return HeldItem::Pistol;
    case WeaponType::Shotgun: return HeldItem::Shotgun;
    case WeaponType::Grenade: return arsenal.Ammo() > 0 ? HeldItem::Grenade : HeldItem::None;
    case WeaponType::Rifle:
    default: return HeldItem::Rifle;
    }
}

void Game::UpdateShooting()
{
    if (player.IsDowned())
    {
        // Унасан: зөвхөн гар буугаар (босгох хүртэл өөрийгөө хамгаална)
        if (!arsenal.Has(WeaponType::Pistol)) return;
        if (arsenal.Current() != WeaponType::Pistol)
        {
            weaponBeforeDown = (int)arsenal.Current();
            arsenal.Select(WeaponType::Pistol);
        }
    }
    else if (weaponBeforeDown >= 0)
    {
        // Босгогдсон: унахаас өмнөх зэвсэг рүүгээ
        if (arsenal.Has((WeaponType)weaponBeforeDown)) arsenal.Select((WeaponType)weaponBeforeDown);
        weaponBeforeDown = -1;
    }
    if (player.IsTraversing() || player.IsSwimming())
    {
        return; // шат, цонхоор гарч байхдаа, сэлж байхдаа буудахгүй
    }

    // --- Зэвсэг сонгох. Дайчин: 1 хутга, 2 гар буу, 3 автомат, 4 үрлэн буу, 5 гранат.
    //     Мэргэн буудагч: 1 хутга, 2 гар буу, 3 дурантай буу. ---
    for (int i = 0; i < arsenal.SlotCount() && !player.IsDowned(); ++i)
    {
        if (InKeyPressed(KEY_ONE + i))
        {
            arsenal.Select(arsenal.SlotWeapon(i));
        }
    }
    player.SetHeld(HeldFor(arsenal.Current()));
    if ((int)player.Held() != lastHeldItem)
    {
        if (lastHeldItem >= 0) weaponRaise = 0.0f;
        lastHeldItem = (int)player.Held();
    }

    if (InKeyPressed(KEY_R))
    {
        arsenal.Reload();
    }

    // Автомат зэвсэг товчийг дарж байхад, бусад нь товшилт бүрд нэг удаа
    const bool autoUse = options.screenshotPath && options.weapon > 0; // туршилтын горим
    const bool trigger = autoUse || autoFire || (arsenal.Spec().automatic ? InMouseDown(MOUSE_BUTTON_LEFT)
                                                                          : InMousePressed(MOUSE_BUTTON_LEFT));
    if (!trigger)
    {
        return;
    }

    player.AimAtPoint(CrosshairTarget());
    if (gunnerVehicle >= 0 && garage.At(gunnerVehicle).type == VehicleType::Armored)
    {
        // Хуягт машины пулемёт урдаасаа ±kArmorTraverse-ээс цааш эргэхгүй: тийш буудахгүй
        const Vehicle& vehicle = garage.At(gunnerVehicle);
        const Vector3 target = CrosshairTarget();
        const float yaw = std::atan2(target.x - vehicle.position.x, target.z - vehicle.position.z);
        if (std::fabs(std::remainder(yaw - vehicle.heading, 2.0f * PI)) > kArmorTraverse) return;
    }
    if (!arsenal.TryUse())
    {
        return;
    }
    ++myStats.shots;

    // Онилгооны туяа: камераас дэлгэцийн төв рүү
    const Camera3D& cam = camera.Get();
    const Vector3 toTarget = Vector3Subtract(cam.target, cam.position);
    const float targetDistance = Vector3Length(toTarget);
    const Ray aim = { cam.position, Vector3Scale(toTarget, 1.0f / targetDistance) };
    // Дуран хараагаар харахад камер нүдэн дээр байгаа тул камер, тоглогч хоёрын хоорондох зай тэг.
    const float cameraDistance = camera.IsScoped() || camera.IsFirstPerson() ? 0.0f : targetDistance;

    const Vector3 hand = Vector3Add(player.Position(), { 0.0f, 1.4f, 0.0f });
    switch (arsenal.Current())
    {
    case WeaponType::Knife: Audio::Play(Sfx::Knife, hand); UseKnife(aim, cameraDistance); break;
    case WeaponType::Grenade:
        Audio::Play(Sfx::Throw, hand);
        ThrowGrenade(aim);
        ChatterPlayer(VoiceLine::Grenade);
        break;
    case WeaponType::Launcher: Audio::Play(Sfx::Launcher, hand); FireLauncher(aim, cameraDistance); break;
    default:
        Audio::Play(arsenal.Current() == WeaponType::Pistol ? Sfx::Pistol
                    : arsenal.Current() == WeaponType::Shotgun ? Sfx::Shotgun
                    : arsenal.Current() == WeaponType::Sniper ? Sfx::Sniper : Sfx::Rifle,
                    hand, 0.9f);
        FireGun(aim, cameraDistance);
        break;
    }
}

Vector3 Game::EffectMuzzle() const
{
    // Хуягт машины пулемётод: сумны мөр пулемётын амснаас
    if (gunnerVehicle >= 0 && garage.At(gunnerVehicle).type == VehicleType::Armored) return garage.TurretMuzzle(gunnerVehicle);
    // 1-р этгээдийн үед сумны мөр, амны гал дэлгэц дээрх бууны амнаас гарна.
    return camera.IsFirstPerson() ? ViewModelMuzzle(camera.Get(), player.Held(), camera.AimBlend()) : player.MuzzlePosition();
}

Vector3 Game::CrosshairTarget() const
{
    // Дэлгэцийн төвийн туяа хана, газар эсвэл зомбид тусах цэг: буу яг энэ цэг рүү чиглэнэ.
    const Camera3D& cam = camera.Get();
    const Vector3 toTarget = Vector3Subtract(cam.target, cam.position);
    const float targetDistance = Vector3Length(toTarget);
    const Ray ray = { cam.position, Vector3Scale(toTarget, 1.0f / targetDistance) };
    const float cameraDistance = camera.IsScoped() || camera.IsFirstPerson() ? 0.0f : targetDistance;
    const float wall = world.RayDistance(ray, cameraDistance + 150.0f);
    const ZombieHit hit = horde.Raycast(ray, cameraDistance * 0.9f, wall);
    // Тоглогчийн ард (камер, тоглогч хоёрын дунд) байх цэг рүү онилохгүй.
    const float distance = std::max(hit.index >= 0 ? hit.distance : wall, cameraDistance + 1.0f);
    return Vector3Add(ray.position, Vector3Scale(ray.direction, distance));
}

void Game::UseKnife(Ray aim, float cameraDistance)
{
    player.StartAction(0.38f);

    // Эхлээд онилсон зомби (толгой эсэхийг ялгана), үгүй бол урд байгаа хамгийн ойрынх.
    int target = -1;
    bool head = false;
    Vector3 point = {};

    const ZombieHit hit = horde.Raycast(aim, cameraDistance * 0.9f, cameraDistance + kKnifeReach + 1.5f);
    if (hit.index >= 0)
    {
        const Zombie& zombie = horde.At(hit.index);
        if (HorizontalDistance(player.Position(), zombie.mover.position) <= kKnifeReach + zombie.Radius())
        {
            target = hit.index;
            head = hit.headshot;
            point = Vector3Add(aim.position, Vector3Scale(aim.direction, hit.distance));
        }
    }
    if (target < 0)
    {
        target = horde.NearestInFront(player.Position(), camera.Yaw(), kKnifeReach);
        if (target >= 0)
        {
            point = horde.At(target).Chest();
        }
    }
    if (target < 0)
    {
        return; // агаарт хатгасан
    }

    // Биед 5, толгойд 2 удаа хатгахад үхнэ (зомбины төрлөөс үл хамаарна).
    horde.DamageFraction(target, head ? kKnifeHeadFraction : kKnifeBodyFraction);
    if (coopGuest)
    {
        // Зочин: хутганы хохирлыг хост тооцно (DamageFraction-тэй ижил томьёо)
        const Zombie& zombie = horde.At(target);
        const float fraction = (head ? kKnifeHeadFraction : kKnifeBodyFraction) * (zombie.boss ? 0.12f : 1.0f);
        net.SendHit(zombie.id, zombie.maxHealth * fraction + 0.01f, head);
    }
    particles.Blood(point, Vector3Negate(aim.direction), head ? 10 : 6);
}

void Game::FireGun(Ray aim, float cameraDistance)
{
    const WeaponSpec& spec = arsenal.Spec();
    const Vector3 muzzle = EffectMuzzle();

    // Тархалтыг тооцох тэнхлэгүүд (онилгооны чиглэлд перпендикуляр)
    const Vector3 side = Vector3Normalize(Vector3CrossProduct(aim.direction, { 0.0f, 1.0f, 0.0f }));
    const Vector3 up = Vector3CrossProduct(side, aim.direction);

    // Тулаан (Counter-Strike шиг): анхны сум зогсож байхад нарийн; явж, гүйж, үсэрч байхад, олон сум дараалан
    // буудахад (буудахгүй хэсэг байхад буурна) тархалт өснө. Дурангүй мэргэн буу оногдохгүй шахам.
    float spread = spec.spread * player.SpreadScale();
    if (battleActive && !arsenal.Mounted())
    {
        const float moving = std::clamp(player.HorizontalSpeed() / config.walkSpeed, 0.0f, 1.0f);
        spread += (spec.pellets > 1 ? 0.01f : 0.045f) * moving * player.SpreadScale();
        if (!player.IsGrounded()) spread += 0.09f;
        if (spec.pellets == 1) spread += 0.0028f * std::min(sprayHeat, 10.0f) * player.SpreadScale();
        if (arsenal.Current() == WeaponType::Sniper && !camera.IsScoped()) spread += 0.05f;
        sprayHeat += 1.0f;
        sprayShotAt = GetTime();
    }
    for (int pellet = 0; pellet < spec.pellets; ++pellet)
    {
        const float angle = (float)GetRandomValue(0, 359) * DEG2RAD;
        // Суусан, хэвтсэн үед буу тогтвортой: тархалт багасна.
        const float offset = spread * std::sqrt((float)GetRandomValue(0, 1000) / 1000.0f);
        Vector3 direction = aim.direction;
        direction = Vector3Add(direction, Vector3Scale(side, std::cos(angle) * offset));
        direction = Vector3Add(direction, Vector3Scale(up, std::sin(angle) * offset));
        const Ray ray = { aim.position, Vector3Normalize(direction) };

        const float reach = cameraDistance + spec.range;
        const float wallDistance = world.RayDistance(ray, reach);
        const ZombieHit hit = horde.Raycast(ray, cameraDistance * 0.9f, wallDistance);

        // Бензинтэй торх зомби, хананаас өмнө байвал сум түүнд тусна.
        float barrelDistance = 0.0f;
        const int barrel = barrels.Raycast(ray, cameraDistance * 0.9f, hit.index >= 0 ? hit.distance : wallDistance, barrelDistance);
        if (barrel >= 0)
        {
            barrels.Damage(barrel, arsenal.Damage());
            if (coopGuest) net.SendBarrelHit(barrel, arsenal.Damage());
            const Vector3 at = Vector3Add(ray.position, Vector3Scale(ray.direction, barrelDistance));
            // (буутай камерт өөрийн сумны шугам харагдахгүй)
            if (!camera.IsFirstPerson()) tracers.Add(muzzle, at, YELLOW);
            particles.Flash(at, Vector3Negate(ray.direction)); // оч
            continue;
        }

        // Унаа (машин, морь) зомби, хананаас өмнө байвал сум түүнд тусна. Өөрийн болон багийн унааг буудахгүй.
        float vehicleDistance = 0.0f;
        const int ownVehicle = RideVehicle();
        const int vehicle = garage.Raycast(ray, cameraDistance * 0.9f, hit.index >= 0 ? hit.distance : wallDistance, ownVehicle,
                                           teamVehicle, vehicleDistance);

        // Тулаан: эсрэг багийн хүн зомби, хана, унаанаас өмнө байвал сум түүнд тусна
        if (battleActive)
        {
            float humanDistance = 0.0f;
            HitZone zone = HitZone::None;
            int human = RaycastHumans(ray, cameraDistance * 0.9f,
                                      vehicle >= 0 ? vehicleDistance : hit.index >= 0 ? hit.distance : wallDistance,
                                      humanDistance, zone);
            if (human != -1)
            {
                // 3-р этгээдийн камер мөрөн дээгүүр харж байгаа ч сум тоглогчийн нүднээс (буу) гарна: хооронд нь хана,
                // булан байвал сум тэнд тусна (булангаас толгой гаргалгүй буудаж болохгүй). Нүднээс: буу хананд
                // наалдсан үед амсар хананы цаана гарч болно.
                const Vector3 at = Vector3Add(ray.position, Vector3Scale(ray.direction, humanDistance));
                const Vector3 from = Vector3Add(player.Position(), { 0.0f, 1.55f - player.CameraDrop(), 0.0f });
                const float span = Vector3Distance(from, at);
                if (span > 0.3f && !camera.IsFirstPerson() && !camera.IsScoped())
                {
                    const Ray line = { from, Vector3Scale(Vector3Subtract(at, from), 1.0f / span) };
                    const float blocked = world.RayDistance(line, span);
                    if (blocked < span - 0.25f)
                    {
                        const Vector3 wall = Vector3Add(from, Vector3Scale(line.direction, blocked));
                        if (!camera.IsFirstPerson()) tracers.Add(muzzle, wall, YELLOW);
                        if (pellet == 0) localShotEnd = wall;
                        particles.Dust(wall);
                        continue;
                    }
                }
            }
            if (human != -1)
            {
                // Хаана оносноос: толгой 4, гэдэс 1.25, цээж, гар 1, хөл 0.75 дахин
                const bool humanHead = zone == HitZone::Head;
                // Тулаан: суурин пулемёт (хуягт машин, нисдэг тэрэг) хүнд хэт хүчтэй байсан тул хагас хохирол
                const float damage = arsenal.Damage() * HitZoneMultiplier(zone) * (arsenal.Mounted() ? 0.5f : 1.0f);
                if (options.screenshotPath) TraceLog(LOG_INFO, "HIT: player -> human %d zone %d damage %.1f at %.1f m", human, (int)zone, damage, humanDistance);
                // (хүн хоорондын хохирол: зочны оноолтыг хост өсгөнө, хост өөрийнхийг энд)
                if (coopGuest) net.SendHitHuman((uint32_t)human, damage);
                else if (human <= kGuestTarget) DamageGuest(kGuestTarget - human, damage * PvpScale());
                else squad.Damage(human, damage * PvpScale(), "тоглогчийн сум");
                const Vector3 at = Vector3Add(ray.position, Vector3Scale(ray.direction, humanDistance));
                if (!camera.IsFirstPerson()) tracers.Add(muzzle, at, humanHead ? RED : YELLOW);
                if (pellet == 0) localShotEnd = at;
                particles.Blood(at, Vector3Negate(ray.direction), humanHead ? 12 : 6);
                if (pellet == 0) Audio::Play(Sfx::Hit, at, humanHead ? 0.6f : 0.4f);
                MarkHit(humanHead ? 1 : 0);
                continue;
            }
        }

        if (vehicle >= 0)
        {
            // Дугуй (их биеэс өмнө тусвал): нэг сумаар хагарна. Их бие: загварын гадаргууд сумны ором үлдэнэ.
            float wheelDistance = 0.0f, bodyDistance = vehicleDistance + 3.0f;
            Vector3 bodyPoint = {}, bodyNormal = {};
            const bool body = garage.SurfaceHit(vehicle, ray, vehicleDistance + 3.0f, bodyPoint, bodyNormal);
            if (body) bodyDistance = Vector3Distance(ray.position, bodyPoint);
            const int wheel = garage.RaycastWheel(vehicle, ray, vehicleDistance + 3.0f, wheelDistance);
            if (wheel >= 0 && wheelDistance <= bodyDistance + 0.02f)
            {
                const Vector3 tire = Vector3Add(ray.position, Vector3Scale(ray.direction, wheelDistance));
                if (!camera.IsFirstPerson()) tracers.Add(muzzle, tire, YELLOW);
                if (pellet == 0) localShotEnd = tire;
                if (garage.BurstTire(vehicle, wheel))
                {
                    if (options.screenshotPath) TraceLog(LOG_INFO, "HIT: tire burst on vehicle %d wheel %d", vehicle, wheel);
                    // Хагарах: хүчтэй "пах" (богино тэсрэлт), резин, тоос үсэрнэ
                    Audio::Play(Sfx::Explosion, tire, 0.32f, 2.6f);
                    particles.Kickup(tire, { 0.0f, 1.8f, 0.0f }, { 48, 46, 44, 255 });
                    particles.Dust(tire);
                }
                else
                {
                    particles.Dust(tire);
                }
                if (!garage.At(vehicle).wrecked) HitVehicle(vehicle, arsenal.Damage() * 0.25f, tire, ray.direction);
                continue;
            }
            const Vector3 at = body ? bodyPoint : Vector3Add(ray.position, Vector3Scale(ray.direction, vehicleDistance));
            if (!camera.IsFirstPerson()) tracers.Add(muzzle, at, YELLOW);
            if (pellet == 0) localShotEnd = at;
            if (body) garage.AddHole(vehicle, bodyPoint, bodyNormal);
            if (options.screenshotPath) TraceLog(LOG_INFO, "HIT: vehicle %d body %s", vehicle, body ? "hole" : "(no surface)");
            HitVehicle(vehicle, arsenal.Damage(), at, ray.direction);
            continue;
        }

        const float distance = hit.index >= 0 ? hit.distance : wallDistance;
        const Vector3 end = Vector3Add(ray.position, Vector3Scale(ray.direction, distance));
        if (!camera.IsFirstPerson()) tracers.Add(muzzle, end, hit.headshot ? RED : YELLOW);
        if (pellet == 0) localShotEnd = end; // хамтарсан тоглолт: нөгөө талд сумны мөр зурна

        if (hit.index >= 0)
        {
            // Толгойд оновол нэг сумаар устгана. Аварга зомби л үл хамаарна: толгойд гурав дахин хохирол.
            const float headshot = horde.At(hit.index).boss ? arsenal.Damage() * 3.0f : kHeadshotDamage;
            if (coopGuest) net.SendHit(horde.At(hit.index).id, hit.headshot ? headshot : arsenal.Damage(), hit.headshot);
            horde.Damage(hit.index, hit.headshot ? headshot : arsenal.Damage());
            MarkHit(horde.At(hit.index).health <= 0.0f ? 2 : hit.headshot ? 1 : 0);
            if (hit.headshot && pellet == 0) ++myStats.headshots;
            particles.Blood(end, Vector3Negate(ray.direction), hit.headshot ? 14 : (spec.pellets > 1 ? 3 : 7));
            if (pellet == 0) Audio::Play(Sfx::Hit, end, hit.headshot ? 0.6f : 0.4f);
        }
        else if (wallDistance < reach)
        {
            particles.Dust(end); // газар эсвэл хананд туссан
            // Барилгын хананд: харагдах хананы хавтгайд сумны ором (мөргөлдөөний хайрцаг хананаас 1 м хүртэл зөрдөг)
            float facadeDistance = 0.0f;
            Vector3 normal = {};
            if (world.FacadeHit(ray, wallDistance + 1.2f, facadeDistance, normal) && facadeDistance > wallDistance - 1.2f)
            {
                bulletHoles.Add(Vector3Add(ray.position, Vector3Scale(ray.direction, facadeDistance)), normal, false);
                if (options.screenshotPath) TraceLog(LOG_INFO, "HIT: wall hole at %.1f m", facadeDistance);
            }
        }
    }

    // Буун дуунд ойр орчмын зомби сэрж, дуу гарсан зүг рүү (байшин дотор байсан ч) дайрна.
    horde.AlertAround(player.Position(), 95.0f);

    // Бууны эффект: ухралт, амны гал, баруун тийш үсрэх хонгио
    const float facing = player.Facing();
    const Vector3 rightSide = { -std::cos(facing), 0.0f, std::sin(facing) };
    const Vector3 forward = { std::sin(facing), 0.0f, std::cos(facing) };
    player.OnFired();
    ++localShots;
    {
        // Камерын ухралт: зэвсгээс хамаарна (суусан, хэвтсэн үед бага)
        float kick = 0.006f;
        switch (arsenal.Current())
        {
        case WeaponType::Pistol: kick = 0.011f; break;
        case WeaponType::Shotgun: kick = 0.03f; break;
        case WeaponType::Sniper: kick = 0.035f; break;
        default: break;
        }
        kick *= player.SpreadScale() * (InTouchMode() ? 0.6f : 1.0f);
        camera.Kick(kick * 0.35f * (float)GetRandomValue(-100, 100) / 100.0f, kick);
        if (arsenal.Current() == WeaponType::Shotgun || arsenal.Current() == WeaponType::Sniper) camera.Shake(0.12f);
    }
    particles.Flash(muzzle, Vector3Normalize(Vector3Add(aim.direction, forward)));
    particles.Shell(Vector3Add(muzzle, Vector3Scale(forward, -0.4f)), rightSide);
}

void Game::FireLauncher(Ray aim, float cameraDistance)
{
    // Пуужин мөрөн дээрх хоолойноос гарч, загалмайн зааж буй цэг рүү шулуун ниснэ.
    const float reach = cameraDistance + arsenal.Spec().range;
    const float wall = world.RayDistance(aim, reach);
    const ZombieHit hit = horde.Raycast(aim, cameraDistance * 0.9f, wall);
    const float distance = hit.index >= 0 ? hit.distance : wall;
    const Vector3 target = Vector3Add(aim.position, Vector3Scale(aim.direction, distance));

    const Vector3 muzzle = EffectMuzzle();
    const Vector3 direction = Vector3Normalize(Vector3Subtract(target, muzzle));
    grenades.Launch(muzzle, Vector3Scale(direction, kRocketSpeed), false, RideVehicle());
    if (net.Connected() && (coopGuest || AnyGuest())) net.SendProjectile(1, muzzle, Vector3Scale(direction, kRocketSpeed));
    horde.AlertAround(player.Position(), 130.0f);

    // Харвалтын гал урд, ард хоёр талаас; хүчтэй ухралт
    const float facing = player.Facing();
    const Vector3 backward = { -std::sin(facing), 0.0f, -std::cos(facing) };
    player.OnFired();
    particles.Flash(muzzle, direction);
    particles.Flash(Vector3Add(muzzle, Vector3Scale(backward, 1.6f)), backward);
    particles.Dust(Vector3Add(muzzle, Vector3Scale(backward, 2.2f)));
}

void Game::ThrowGrenade(Ray aim)
{
    player.StartAction(0.7f);

    // Онилсон зүг рүү, бага зэрэг дээш нум зуруулж шиднэ.
    const Vector3 from = HumanoidLocalToWorld(player.Position(), player.Facing(), HumanoidMuzzleFor(HeldItem::Grenade));
    Vector3 velocity = Vector3Scale(aim.direction, 15.0f);
    velocity.y += 5.0f;
    grenades.Throw(from, velocity);
    if (net.Connected() && (coopGuest || AnyGuest())) net.SendProjectile(0, from, velocity);
}

void Game::SpawnVehicles()
{
    garage.Clear();
    for (GuestPeer& peer : guests)
    {
        peer.sentVehiclePosition.clear(); // шинэ унаанууд: зочинд дахин илгээнэ
        peer.sentVehicleHealth.clear();
    }
    world.SetVehicleBlockers({}); // (өмнөх тоглолтын унаанууд байрлалд нөлөөлөхгүй: хост, зочин хоёрт ижил)

    // Аймгийн хилийн дотор байгаа цэгүүдэд л байрлуулна.
    // Суурингууд үе бүрд өөр тул хүссэн цэг дээр барилга, хашаа таарч болно: ойролцоох чөлөөт цэгийг хайна.
    auto place = [&](VehicleType type, float x, float z, float headingDegrees) {
        const float radius = SpecFor(type).radius + 0.3f;
        for (int attempt = 0; attempt < 14; ++attempt)
        {
            // Эхлээд хүссэн цэг, дараа нь тойрог тойргоор холдоно.
            const float ring = (float)((attempt + 7) / 8) * 3.5f;
            const float angle = (float)attempt * 0.785f;
            const float px = x + std::sin(angle) * ring, pz = z + std::cos(angle) * ring;
            if (!world.InsideBoundary(px, pz) || world.InteriorAt(px, pz) >= 0)
            {
                continue;
            }

            Vector3 resolved = { px, 0.0f, pz };
            world.ResolveHorizontal(resolved, radius, 1.6f, 0.3f); // (хашаа, бусад унаатай давхцахгүй)
            if (HorizontalDistance(resolved, { px, 0.0f, pz }) < 0.05f)
            {
                garage.Add(type, { px, world.GroundHeight(px, pz), pz }, headingDegrees * DEG2RAD);
                return;
            }
        }
    };

    // Эхлэх цэгийн дэргэд төрөл бүрээс нэг: засмал замын хоёр хажууд
    place(VehicleType::Jeep, -5.0f, -7.0f, 90.0f);
    place(VehicleType::Motorcycle, -3.0f, 6.6f, 90.0f);
    place(VehicleType::Trike, -9.5f, 6.8f, 90.0f);
    place(VehicleType::Horse, 14.0f, 7.6f, 60.0f);
    place(VehicleType::Truck, 22.0f, -14.0f, 90.0f); // ачааны машин: шатахуун түгээх газрын дэргэд
    place(VehicleType::Hatchback, -12.0f, -7.0f, 90.0f); // Yaris: жийпийн ард
    place(VehicleType::Suv, -19.0f, -7.0f, 90.0f);       // X-Trail
    place(VehicleType::Sedan, -26.0f, -7.0f, 90.0f);     // Crown
    place(VehicleType::Compact, -17.0f, 6.8f, 90.0f);    // Aqua: замын нөгөө талд, гурван дугуйтын ард

    // Нисдэг тэрэг (Ми-8): заставын (-48, 17) дэргэд 35-80 м-т, их бие (18 м) багтах чөлөөт газар (барилга, хашаа,
    // модгүй 8 м радиус); заставаас холдох зүг рүү харна
    {
        const Vector2 post = { -48.0f, 17.0f };
        bool parked = false;
        for (float ring : { 35.0f, 50.0f, 65.0f, 80.0f })
        {
            for (int k = 0; k < 8 && !parked; ++k)
            {
                const float angle = (float)k * PI * 0.25f + 0.3f;
                const float px = post.x + std::sin(angle) * ring, pz = post.y + std::cos(angle) * ring;
                if (!world.InsideBoundary(px, pz) || world.InteriorAt(px, pz) >= 0) continue;
                Vector3 probe = { px, 0.0f, pz };
                world.ResolveHorizontal(probe, 8.0f, 4.0f, 0.3f);
                if (HorizontalDistance(probe, { px, 0.0f, pz }) > 0.05f) continue;
                const float ground = world.GroundHeight(px, pz);
                if (world.SurfaceHeightAt(px, pz, ground + 30.0f) > ground + 0.3f) continue; // дээвэр, саадын орой
                garage.Add(VehicleType::Helicopter, { px, ground, pz }, angle);
                TraceLog(LOG_INFO, "VEHICLES: helicopter at (%.0f, %.0f)", px, pz);
                parked = true;
            }
            if (parked) break;
        }
        if (!parked) place(VehicleType::Helicopter, post.x + 40.0f, post.y + 30.0f, 0.0f);
    }

    // Хуягт машин (дээврийн пулемёттой): заставын дэргэд
    place(VehicleType::Armored, -34.0f, 36.0f, 90.0f);
    if (garage.Count() > 0 && garage.At(garage.Count() - 1).type == VehicleType::Armored)
    {
        TraceLog(LOG_INFO, "VEHICLES: armored at (%.0f, %.0f)", garage.At(garage.Count() - 1).position.x, garage.At(garage.Count() - 1).position.z);
    }

    // Талбараар тархсан нэмэлт унаа: суурин, шатахуун түгээх газар, цэргийн пост, малчдын отор
    place(VehicleType::Trike, 37.0f, -8.6f, -90.0f);
    place(VehicleType::Jeep, -40.0f, -13.0f, 0.0f);
    place(VehicleType::Truck, -30.0f, 16.0f, -90.0f); // заставын цэргийн машин
    place(VehicleType::Motorcycle, 23.0f, 60.0f, 180.0f);
    int index = 0;
    for (const Vector2& camp : world.GetLayout().camps)
    {
        place(VehicleType::Horse, camp.x - 1.5f, camp.y - 2.0f, 40.0f * (float)index);
        if (index % 2 == 0)
        {
            place(VehicleType::Motorcycle, camp.x - 9.0f, camp.y + 9.0f, 120.0f);
        }
        ++index;
    }

    // Улаанбаатарын хот: гудамжны захаар тархсан унаж болох машинууд (Yaris, X-Trail, Crown, Aqua, жийп, ачааны машин, мотоцикл)
    // ба ШТС бүрийн дэргэд нэг машин
    if (world.CityActive())
    {
        static const VehicleType kCityVehicles[] = { VehicleType::Hatchback, VehicleType::Suv, VehicleType::Jeep, VehicleType::Compact,
                                                     VehicleType::Suv, VehicleType::Motorcycle, VehicleType::Truck, VehicleType::Hatchback,
                                                     VehicleType::Sedan, VehicleType::Jeep };
        int k = 0;
        for (const Vector3& spot : CityVehicleSpots())
        {
            place(kCityVehicles[k++ % 10], spot.x, spot.z, spot.y * RAD2DEG);
        }
        for (const CityPoi& poi : CurrentCity().pois)
        {
            if (poi.kind == CityPoiKind::Station)
            {
                place(k++ % 2 ? VehicleType::Hatchback : VehicleType::Truck, poi.position.x + 22.0f, poi.position.y - 14.0f, 90.0f);
            }
        }
    }

    // Жижиг суурин бүрд: гудамжинд жийп, Yaris, гурван дугуйт, X-Trail, Crown, Aqua ээлжлэн
    index = 0;
    static const VehicleType kHamletVehicles[] = { VehicleType::Jeep, VehicleType::Hatchback, VehicleType::Trike, VehicleType::Suv,
                                                   VehicleType::Sedan, VehicleType::Compact };
    for (const Vector2& hamlet : world.GetLayout().hamlets)
    {
        place(kHamletVehicles[index % 6], hamlet.x - 30.0f, hamlet.y - 5.0f, 180.0f);
        ++index;
    }

    // Замуудын дагуу (хот, хээр тал): 260-420 м тутамд замын хажууд санамсаргүй төрлийн унаа (аймаг бүрд ижил
    // байрлал: хамтарсан тоглолтод хост, зочин хоёрт таарна). 70 хүртэл (хотын гудамж нягт), нийт 200-аас хэтрэхгүй
    // (snapshot-ын унааны дугаар 8 бит).
    {
        const int limit = std::min(200, garage.Count() + 70);
        static const VehicleType kRoadVehicles[] = { VehicleType::Compact, VehicleType::Truck, VehicleType::Suv, VehicleType::Motorcycle,
                                                     VehicleType::Hatchback, VehicleType::Trike, VehicleType::Sedan, VehicleType::Suv };
        uint32_t seed = (uint32_t)(provinceIndex + 1) * 2654435761u;
        auto random = [&]() {
            seed = seed * 1664525u + 1013904223u;
            return (float)(seed >> 8) / 16777216.0f;
        };
        for (const Road& road : world.GetLayout().roads)
        {
            float along = 60.0f + random() * 200.0f;
            for (size_t k = 1; k < road.points.size() && garage.Count() < limit; ++k)
            {
                const Vector2 a = road.points[k - 1], b = road.points[k];
                const float length = Vector2Distance(a, b);
                if (length < 0.1f) continue;
                const Vector2 dir = Vector2Scale(Vector2Subtract(b, a), 1.0f / length);
                while (along < length && garage.Count() < limit)
                {
                    const float side = random() < 0.5f ? 1.0f : -1.0f;
                    const float offset = (road.halfWidth + 2.4f) * side;
                    const Vector2 at = Vector2Add(a, Vector2Scale(dir, along));
                    const float heading = std::atan2(dir.x, dir.y) * RAD2DEG + (side > 0.0f ? 180.0f : 0.0f);
                    place(kRoadVehicles[(size_t)(random() * 8.0f) % 8], at.x - dir.y * offset, at.y + dir.x * offset, heading);
                    along += 260.0f + random() * 160.0f;
                }
                along -= length;
            }
        }
    }
    TraceLog(LOG_INFO, "VEHICLES: %d in the province", garage.Count());
}

Game::Interaction Game::FindInteraction() const
{
    Interaction result;
    const Vector3 position = player.Position();

    // Хамтарсан тоглолт: нөгөө тоглогчийн газардсан нисдэг тэргэнд буудагчаар сууж болно (тулаанд биш)
    if (!battleActive && (coopGuest || AnyGuest()) && RideVehicle() < 0 && player.IsAlive() && !player.IsTraversing())
    {
        int crew = -1;
        ForEachOtherPlayer([&](const RemoteFigure& pilot, const std::string&, int) {
            const int heli = pilot.vehicle;
            if (pilot.alive && heli >= 0 && heli < garage.Count() && !(pilot.flags & Net::kPassenger) &&
                IsHelicopter(garage.At(heli).type) && !garage.At(heli).wrecked && !garage.Airborne(heli) &&
                HorizontalDistance(position, garage.At(heli).position) < 9.0f &&
                std::fabs(position.y - garage.At(heli).position.y) < 2.5f) // (дээвэр дээр буусан бол олсоор авирч очно)
            {
                crew = heli;
            }
        });
        if (crew >= 0)
        {
            result.crew = crew;
            return result;
        }
    }

    int vehicle = garage.Nearest(position, kMountDistance);
    if (vehicle >= 0 && garage.At(vehicle).occupied) vehicle = -1; // нөгөө тоглогч (эсвэл түүний баг) сууж яваа
    const int door = world.NearestDoor(position, kDoorDistance);

    float vehicleDistance = 1e9f, doorDistance = 1e9f;
    if (vehicle >= 0)
    {
        vehicleDistance = HorizontalDistance(position, garage.At(vehicle).position) - SpecFor(garage.At(vehicle).type).radius;
    }
    if (door >= 0)
    {
        doorDistance = world.DoorDistance(door, position);
    }

    // Шат, цонх: эхлэх цэг нь хамгийн ойр байвал (хаалга, унаанаас ойр) түүнийг сонгоно.
    const int passage = player.IsTraversing() ? -1 : world.NearestPassage(position, kPassageDistance);
    float passageDistance = 1e9f;
    if (passage >= 0)
    {
        passageDistance = HorizontalDistance(position, world.GetPassage(passage).from);
    }

    if (passage >= 0 && passageDistance < std::min(vehicleDistance, doorDistance)) result.passage = passage;
    else if (vehicle >= 0 && vehicleDistance <= doorDistance) result.vehicle = vehicle;
    else if (door >= 0) result.door = door;
    else if (player.IsAlive() && !player.IsTraversing() && !garage.IsDriving())
    {
        // Хашааны дэргэд камерын зүг рүү: давж гарна (хаалганы дэргэд бол хаалгыг нь нээнэ)
        const Vector3 look = Vector3Subtract(camera.Get().target, camera.Get().position);
        const Vector2 dir = Vector2Normalize({ look.x, look.z });
        result.fence = world.FindVault(position, dir, 1.3f, config.playerRadius, 3.0f, result.vault);
    }
    return result;
}

void Game::UpdateSounds(float dt, float throttle)
{
    const Camera3D& view = camera.Get();
    Audio::SetListener(view.position, Vector3Subtract(view.target, view.position));

    // Сум цэнэглэж эхлэх агшин
    const bool reloading = arsenal.IsReloading();
    if (reloading && !wasReloading)
    {
        Audio::Play(Sfx::Reload, Vector3Add(player.Position(), { 0.0f, 1.3f, 0.0f }), 0.8f);
        if (horde.Nearest(player.Position(), 25.0f) >= 0) ChatterPlayer(VoiceLine::Reload); // тулааны дунд л
    }
    wasReloading = reloading;

    // Зомбинууд хааяа гинших, аварга нь архирна (ойрынх нь л)
    groanTimer -= dt;
    if (groanTimer <= 0.0f && horde.Count() > 0)
    {
        groanTimer = 1.6f + 2.2f * (float)GetRandomValue(0, 100) / 100.0f; // хааяа (ядаргаагүй)
        for (int attempt = 0; attempt < 6; ++attempt)
        {
            const int index = GetRandomValue(0, horde.Count() - 1);
            const Zombie& zombie = horde.At(index);
            if (!zombie.IsAlive() || Vector3Distance(zombie.mover.position, view.position) > (zombie.boss ? 120.0f : 30.0f)) continue;
            const Vector3 head = Vector3Add(zombie.mover.position, { 0.0f, 1.6f * zombie.scale, 0.0f });
            if (zombie.boss) Audio::Play(Sfx::BossRoar, head, 1.0f, 1.0f);
            else Audio::Play(Sfx::ZombieGroan, head, 0.55f, zombie.type == ZombieType::Brute ? 0.85f : zombie.type == ZombieType::Runner ? 1.1f : 1.0f);
            break;
        }
    }

    // Хөдөлгүүр: 0 = тоглогчийн унаа, 1 = ойрын бусад хөдөлж буй (багийн) унаа
    auto engineOf = [](const Vehicle& v) {
        if (IsHelicopter(v.type)) return !v.wrecked && v.rotorSpeed > 0.05f ? EngineSound::Rotor : EngineSound::Off; // сэнс
        if (v.wrecked || SpecFor(v.type).fuelRange <= 0.0f || v.fuel <= 0.0f) return EngineSound::Off;
        switch (v.type)
        {
        case VehicleType::Motorcycle: return EngineSound::Moto;
        case VehicleType::Trike: return EngineSound::Trike;
        case VehicleType::Truck:
        case VehicleType::Armored: return EngineSound::Truck;
        default: return EngineSound::Car;
        }
    };
    auto rpmOf = [](const Vehicle& v, float pedal) {
        // Хурдлахад эргэлт жигд өснө (араа солихдоо огцом унахгүй: тасархай "дүх дүх" дуу гаргахгүй)
        if (IsHelicopter(v.type)) return std::clamp(0.15f + 0.6f * v.rotorSpeed + 0.15f * pedal, 0.0f, 1.0f);
        const float ratio = std::clamp(std::fabs(v.speed) / SpecFor(v.type).topSpeed, 0.0f, 1.0f);
        return std::clamp(0.08f + 0.8f * std::pow(ratio, 0.7f) + 0.12f * pedal, 0.0f, 1.0f);
    };
    int nearest = -1;
    float nearestDistance = 80.0f;
    for (int i = 0; i < garage.Count(); ++i)
    {
        const Vehicle& v = garage.At(i);
        // Тоглогчийн унаа ба араас дагаж яваа багийн унаа: давхар хөдөлгүүрийн дуу гаргахгүй
        // (нисдэг тэрэг агаарт зогсож байхад ч сэнс нь сонсогдоно)
        // (жолоочгүй гулсаж буй унаа чимээгүй: морь унахад баг дагуулж явсан машинаасаа буухад хөдөлгүүрийн дуу гардаг байв)
        bool driven = v.occupied || v.remote;
        for (const Soldier& s : squad.All()) driven = driven || (s.alive && s.riding == i);
        if (i == garage.Driven() || i == garage.Escort() || (std::fabs(v.speed) < 0.5f && !IsHelicopter(v.type)) || engineOf(v) == EngineSound::Off ||
            !driven) continue;
        const float d = Vector3Distance(v.position, view.position);
        if (d < nearestDistance) { nearestDistance = d; nearest = i; }
    }
    if (garage.IsDriving())
    {
        const Vehicle& v = garage.At(garage.Driven());
        const float pedal = std::fabs(throttle);
        Audio::SetEngine(0, engineOf(v), rpmOf(v, pedal), pedal, v.position);
    }
    else
    {
        Audio::SetEngine(0, EngineSound::Off, 0.0f, 0.0f, view.position);
    }
    if (nearest >= 0)
    {
        const Vehicle& v = garage.At(nearest);
        Audio::SetEngine(1, engineOf(v), rpmOf(v, 0.6f), 0.6f, v.position);
    }
    else
    {
        Audio::SetEngine(1, EngineSound::Off, 0.0f, 0.0f, view.position);
    }
    UpdateChatter(dt);
    UpdateFeed(dt);
    RecordHostHistory(dt);
    UpdateShrinkZone(dt);
}

namespace
{
    // Үйл явдал бүрийг дахин ярих хүртэлх хугацаа (секунд): байнга давтагдаж уйтгартай болохгүй
    float ChatterDelay(VoiceLine line)
    {
        switch (line)
        {
        case VoiceLine::Spot: return 14.0f;
        case VoiceLine::Enemy: return 12.0f;
        case VoiceLine::Fire: return 5.0f;
        case VoiceLine::Reload: return 25.0f;
        case VoiceLine::Hurt: return 4.0f;
        case VoiceLine::Kill: return 12.0f;
        case VoiceLine::Exploder: return 15.0f;
        case VoiceLine::Boss: return 60.0f;
        case VoiceLine::Swarm: return 35.0f;
        case VoiceLine::Ammo: return 45.0f;
        case VoiceLine::Grenade: return 5.0f;
        case VoiceLine::Vehicle: return 30.0f;
        case VoiceLine::Crate: return 20.0f;
        case VoiceLine::Lost: return 6.0f; // олон цэрэг зэрэг үхвэл нэг л удаа
        case VoiceLine::Idle: return 120.0f;
        default: return 0.0f; // унах, босох, нөхрөө алдах, тушаал: үргэлж
        }
    }
}

bool Game::Chatter(VoiceLine line, int speaker, Vector3 position, float pitch, bool urgent)
{
    float& wait = chatterCooldown[(int)line];
    if (wait > 0.0f || (!urgent && chatterGap > 0.0f)) return false;
    if (!Audio::Say(speaker, line, Vector3Add(position, { 0.0f, 1.6f, 0.0f }), pitch, urgent)) return false;
    wait = ChatterDelay(line);
    chatterGap = 1.5f;
    return true;
}

bool Game::ChatterPlayer(VoiceLine line, bool urgent)
{
    return Chatter(line, std::clamp(activeMember, 0, 2), player.Position(), 1.0f, urgent);
}

bool Game::ChatterNearest(VoiceLine line, Vector3 position, bool urgent)
{
    const ChatterSubject* best = nullptr;
    float bestDistance = 60.0f;
    for (const ChatterSubject& s : chatterSubjects)
    {
        if (!s.alive || s.downed) continue;
        const float d = Vector3Distance(s.position, position);
        if (d < bestDistance)
        {
            bestDistance = d;
            best = &s;
        }
    }
    if (best) return Chatter(line, best->speaker, best->position, best->pitch, urgent);
    return player.IsAlive() && !player.IsDowned() && ChatterPlayer(line, urgent);
}

void Game::UpdateChatter(float dt)
{
    for (float& wait : chatterCooldown) wait = std::max(0.0f, wait - dt);
    chatterGap = std::max(0.0f, chatterGap - dt);

    // Өөрийн багийнхан (тулаанд эсрэг багийнхан ярихгүй). Хост: AI цэргүүд, зочин: хостын илгээсэн төлөв.
    // Дуу хоолой: багийн гишүүн бүр өөрийнх, элсүүлсэн цэргүүд ээлжилж (өндөр нь бага зэрэг өөр).
    chatterSubjects.clear();
    const auto voiceOf = [](int member, int index, float& pitch) {
        pitch = member >= 0 ? 1.0f : 0.93f + 0.035f * (float)(index % 4);
        return member >= 0 ? member % 3 : index % 3;
    };
    if (coopGuest)
    {
        for (size_t i = 0; i < guestView.soldiers.size(); ++i)
        {
            const Net::SoldierState& s = guestView.soldiers[i];
            if (battleActive && !s.guest) continue;
            ChatterSubject subject = { s.position, 0, 1.0f, s.alive != 0, s.alive == 2, s.aiming != 0, s.health, 0 };
            subject.speaker = voiceOf(s.member, (int)i, subject.pitch);
            if (!s.guest) subject.pitch *= 0.96f; // хостын багийнхан
            chatterSubjects.push_back(subject);
        }
    }
    else
    {
        const std::vector<Soldier>& all = squad.All();
        for (size_t i = 0; i < all.size(); ++i)
        {
            const Soldier& s = all[i];
            if (battleActive && s.guestTeam) continue;
            ChatterSubject subject = { s.mover.position, 0, 1.0f, s.alive, s.downed, s.aimHold > 0.0f, s.health, s.kills };
            subject.speaker = voiceOf(s.member, (int)i, subject.pitch);
            if (s.guestTeam) subject.pitch *= 0.96f; // зочны багийнхан
            chatterSubjects.push_back(subject);
        }
    }

    // Өөрчлөлтүүд (баг өөрчлөгдсөн кадрт харьцуулахгүй: индексүүд шилжсэн)
    bool fighting = false;
    if (chatterMemo.size() != chatterSubjects.size())
    {
        chatterMemo.assign(chatterSubjects.size(), {});
        for (size_t i = 0; i < chatterSubjects.size(); ++i)
        {
            const ChatterSubject& s = chatterSubjects[i];
            chatterMemo[i] = { s.alive, s.downed, false, s.health, s.kills, 11.0f }; // анх бай олоход "зомби!"
        }
    }
    for (size_t i = 0; i < chatterSubjects.size(); ++i)
    {
        const ChatterSubject& s = chatterSubjects[i];
        ChatterMemo& memo = chatterMemo[i];
        fighting = fighting || (s.alive && s.aiming);
        if (memo.alive && !s.alive)
        {
            ChatterNearest(VoiceLine::Lost, s.position, true); // нөхрөө алдлаа
        }
        else if (s.alive && s.downed && !memo.downed)
        {
            Chatter(VoiceLine::Downed, s.speaker, s.position, s.pitch, true);
        }
        else if (s.alive && !s.downed && memo.downed)
        {
            Chatter(VoiceLine::Revived, s.speaker, s.position, s.pitch, true);
        }
        else if (s.alive && !s.downed)
        {
            if (s.health < memo.health - 4.0f) Chatter(VoiceLine::Hurt, s.speaker, s.position, s.pitch);
            // Удаан тайван байгаад бай олсон: хэсэг хугацаанд хэлэхийг оролдоно (өөр хүн ярьж байж магадгүй).
            // Ойрхон зомби байхгүй бол хүн (тулаан).
            if (s.aiming && !memo.aiming && memo.calm > 10.0f) memo.spot = 2.5f;
            if (memo.spot > 0.0f)
            {
                memo.spot -= dt;
                const bool human = battleActive && horde.Nearest(s.position, 45.0f) < 0;
                if (Chatter(human ? VoiceLine::Enemy : VoiceLine::Spot, s.speaker, s.position, s.pitch)) memo.spot = 0.0f;
            }
            if (s.kills != memo.kills && GetRandomValue(0, 99) < 40) Chatter(VoiceLine::Kill, s.speaker, s.position, s.pitch);
        }
        memo.calm = s.aiming ? 0.0f : memo.calm + dt;
        memo.alive = s.alive;
        memo.downed = s.downed;
        memo.aiming = s.aiming;
        memo.health = s.health;
        memo.kills = s.kills;
    }

    // Тоглогчийн дүр: унах, босох, нөөц сум дуусах
    const bool playerDowned = player.IsDowned();
    if (playerDowned && !chatterPlayerDowned) ChatterPlayer(VoiceLine::Downed, true);
    if (!playerDowned && chatterPlayerDowned && player.IsAlive()) ChatterPlayer(VoiceLine::Revived, true);
    chatterPlayerDowned = playerDowned;
    if (!player.IsAlive() || playerDowned) return;
    if (ammoReserve < 100 && !chatterLowAmmo) ChatterPlayer(VoiceLine::Ammo);
    chatterLowAmmo = ammoReserve < 100;
    // Тоглогч унаанд суувал багийнхан нь "явцгаая"
    const bool driving = garage.IsDriving();
    if (driving && !chatterDriving && !chatterSubjects.empty()) ChatterNearest(VoiceLine::Vehicle, player.Position());
    chatterDriving = driving;

    // Ойрын зомбиуд (хагас секунд тутамд): тэсрэгч, аварга, бүслэлт, удаан тайван
    chatterScan -= dt;
    if (chatterScan > 0.0f) return;
    chatterScan = 0.5f;
    const Vector3 at = player.Position();
    int close = 0;
    int exploder = -1, boss = -1;
    for (int i = 0; i < horde.Count(); ++i)
    {
        const Zombie& z = horde.At(i);
        if (!z.IsAlive()) continue;
        const float d = Vector3Distance(z.mover.position, at);
        if (d < 18.0f) ++close;
        if (z.exploder && d < 14.0f) exploder = i;
        if (z.boss && d < 70.0f) boss = i;
    }
    if (exploder >= 0) ChatterNearest(VoiceLine::Exploder, horde.At(exploder).mover.position, true);
    else if (boss >= 0) ChatterNearest(VoiceLine::Boss, horde.At(boss).mover.position);
    else if (close >= 12) ChatterNearest(VoiceLine::Swarm, at);
    chatterIdle = fighting || close > 0 || driving ? 0.0f : chatterIdle + 0.5f;
    if (chatterIdle > 60.0f && ChatterNearest(VoiceLine::Idle, at)) chatterIdle = 0.0f;
}

void Game::UpdateVehicles(float dt)
{
    const bool autoDrive = options.screenshotPath && options.ride > 0; // туршилтын горим

    // --- F: унаанд суух / буух, хаалга нээх / хаах ---
    ++missionFrame;
    const bool testUse = options.screenshotPath && options.useFrame > 0 && missionFrame == options.useFrame;
    if ((InKeyPressed(KEY_F) && !player.IsDowned()) || testUse) // (унасан: мөлхөхөөс өөр юу ч хийхгүй)
    {
        if (garage.IsDriving() && garage.Airborne(garage.Driven()))
        {
            SetNotice(InTouchMode() ? "Эхлээд ГАЗАРДАХ товчоор газардана уу" : "Эхлээд газардана уу (Space)", 2.5f);
                Audio::Announce("land_first");
        }
        else if (garage.IsDriving())
        {
            // Унааны зүүн талд бууна (нисдэг тэргэнд: зүүн урд хаалганаас).
            const Vehicle& vehicle = garage.At(garage.Driven());
            const float side = SpecFor(vehicle.type).radius + config.playerRadius + 0.3f;
            Vector3 exit = HumanoidLocalToWorld(vehicle.position, vehicle.heading, { side, 0.0f, 0.0f });
            world.ResolveHorizontal(exit, config.playerRadius, config.playerHeight, config.stepHeight);
            exit.y = world.GroundHeight(exit.x, exit.z);
            if (IsHelicopter(vehicle.type)) exit = HeliExit(vehicle, { { 2.8f, 0.0f, 1.6f }, { -2.8f, 0.0f, 1.6f }, { 0.0f, 0.0f, 9.5f } });
            garage.Dismount();
            player.StopRiding(exit);
        }
        else if (gunnerVehicle >= 0)
        {
            LeaveGunnerSeat();
        }
        else if (heliPassenger >= 0)
        {
            if (garage.Airborne(heliPassenger))
            {
                SetNotice("Нисгэгч газардтал хүлээнэ үү", 2.0f);
                Audio::Announce("wait_pilot");
            }
            else LeaveHelicopterCrew(false);
        }
        else
        {
            // Унаа, хаалга хоёулаа ойр байвал ойрынх нь сонгогдоно.
            const Interaction target = FindInteraction();
            if (target.crew >= 0)
            {
                heliPassenger = target.crew;
                heliPassengerAir = false;
                float doorFacing = 0.0f;
                garage.HelicopterSeat(heliPassenger, HeliSeatOf(heliPassenger, OwnWho()), doorFacing);
                camera.SetView(doorFacing, 0.6f); // хаалганаас гадагш, доош газар луу
                SetNotice("Нисдэг тэргэнд буудагчаар суулаа — нисгэгчийг дагана", 3.0f);
                Audio::Announce("heli_gunner");
            }
            else if (target.vehicle >= 0 && garage.At(target.vehicle).type == VehicleType::Armored && !coopGuest)
            {
                seatChoice = target.vehicle; // жолооч уу, буудагч уу (UpdateSeatChoice)
            }
            else if (target.vehicle >= 0)
            {
                garage.ClearRemote(target.vehicle); // одооноос өөрөө жолоодно (сүлжээний байрлалыг дагахгүй)
                garage.Mount(target.vehicle);
                if (IsHelicopter(garage.At(target.vehicle).type))
                {
                    garage.SetLift(target.vehicle, false);
                    SetNotice(InTouchMode() ? "НИСДЭГ ТЭРЭГ: ӨНДӨР АВАХ товч, дараа нь хүрдээр жолоодно"
                                            : "НИСДЭГ ТЭРЭГ: Space — өндөр авах / газардах, W S урагш хойш, A D эргэх", 5.0f);
                    Audio::Announce("heli_controls");
                }
            }
            else if (target.door >= 0)
            {
                world.SetDoorOpen(target.door, !world.IsDoorOpen(target.door));
                if (coopGuest)
                {
                    net.SendDoor(target.door, world.IsDoorOpen(target.door));
                    pendingDoor = target.door;
                    pendingDoorTimer = 1.0f;
                }
            }
            else if (target.passage >= 0)
            {
                player.StartTraverse(world.GetPassage(target.passage));
            }
            else if (target.fence)
            {
                player.StartTraverse(target.vault);
            }
        }
    }

    // --- Жолоодлого: W/S хий ба тоормос, A/D эргэлт, Space гар тоормос ---
    float throttle = 0.0f, steer = 0.0f;
    bool handbrake = false;
    if (garage.IsDriving())
    {
        const Vector2 axis = InMoveAxis(); // гар (WASD) эсвэл мэдрэгчтэй дэлгэцийн хүрд
        throttle = axis.y;
        steer = axis.x;
        handbrake = InKeyDown(KEY_SPACE);
        if (IsHelicopter(garage.At(garage.Driven()).type))
        {
            // Нисдэг тэрэг: Space өндөр авах / газардах (гар тоормос биш)
            handbrake = false;
            if (InKeyPressed(KEY_SPACE)) garage.SetLift(garage.Driven(), !garage.At(garage.Driven()).lift);
        }
        if (autoDrive) throttle = 1.0f;
        if (autoDrive && options.driftFrame != 0 && missionFrame >= std::abs(options.driftFrame))
        {
            handbrake = options.driftFrame > 0; // сөрөг: тоормосгүй, зөвхөн эргэнэ (шарвах ёсгүй)
            steer = 1.0f;
        }
    }
    // Хашаа: хурдтай дайрсан машин хашааны хэсгийг нураагаад гарна (мотоцикл, морь нураахгүй). Нөгөө тоглогчийн
    // унааг ч хурдаар нь тооцно: хоёр талд ижилхэн нурна.
    for (int i = 0; i < garage.Count(); ++i)
    {
        const Vehicle& vehicle = garage.At(i);
        const VehicleSpec& spec = SpecFor(vehicle.type);
        const float speed = std::fabs(vehicle.speed);
        if (spec.radius < 1.0f || speed < 2.5f) continue;
        const float sign = vehicle.speed > 0.0f ? 1.0f : -1.0f;
        const Vector2 dir = { std::sin(vehicle.heading) * sign, std::cos(vehicle.heading) * sign };
        const int hits = world.BreakFences(vehicle.position, spec.radius * 0.6f + 0.45f + speed * dt * 2.0f, dir, speed);
        if (hits <= 0) continue;
        // Мөргөсөн газраас тоос, үртэс босно
        const Vector3 front = { vehicle.position.x + dir.x * (spec.radius * 0.6f + 0.6f), 0.0f,
                                vehicle.position.z + dir.y * (spec.radius * 0.6f + 0.6f) };
        const float ground = world.GroundHeight(front.x, front.z);
        for (int k = 0; k < 2 + hits * 2; ++k)
        {
            particles.Kickup({ front.x, ground + 0.4f, front.z }, { dir.x * speed * 0.2f, 0.0f, dir.y * speed * 0.2f },
                             Color{ 150, 134, 108, 255 });
        }
        particles.Dust({ front.x, ground + 1.0f, front.z });
        garage.Slow(i, std::pow(0.85f, (float)hits));
        Audio::Play(Sfx::Crash, vehicle.position, std::min(1.0f, speed / 10.0f), 0.8f);
    }
    garage.Update(dt, world, horde, throttle, steer, handbrake, garage.IsDriving() && (InSprint() || autoDrive));
    if (const int crash = garage.TakeCrash(); crash >= 0) HelicopterCrashed(crash);
    for (int i = 0; i < garage.Count(); ++i)
    {
        const Vehicle& v = garage.At(i);
        if (!IsHelicopter(v.type) || v.wrecked || v.altitude > 0.4f) continue;
        if (v.position.y < world.GroundHeight(v.position.x, v.position.z) + 3.0f) continue; // газар дээр
        // Ирмэг хайх нь хүнд: тэрэг 5 м-ээс илүү шилжсэн үед л дахин шалгана
        if (ropeChecked.size() != (size_t)garage.Count()) ropeChecked.assign((size_t)garage.Count(), { 0.0f, -1.0e9f, 0.0f });
        if (Vector3Distance(ropeChecked[(size_t)i], v.position) < 5.0f) continue;
        ropeChecked[(size_t)i] = v.position;
        world.AddRope(v.position, 45.0f); // (энэ дээвэр дээр олс, шат байвал дахин тавихгүй)
    }
    // Нисдэг тэрэг нам нисэх, хөөрөх үед сэнсний салхинд газраас тоос босно
    rotorDust -= dt;
    if (rotorDust <= 0.0f)
    {
        rotorDust = 0.14f;
        for (int i = 0; i < garage.Count(); ++i)
        {
            const Vehicle& v = garage.At(i);
            if (!IsHelicopter(v.type) || v.rotorSpeed < 0.8f || v.altitude > 10.0f || v.wrecked) continue;
            if (Vector3Distance(v.position, camera.Get().position) > 140.0f) continue;
            const float angle = (float)GetRandomValue(0, 359) * DEG2RAD, reach = 3.0f + (float)GetRandomValue(0, 70) * 0.1f;
            const float x = v.position.x + std::sin(angle) * reach, z = v.position.z + std::cos(angle) * reach;
            const float strength = 1.0f - v.altitude / 10.0f;
            const Vector3 out = { std::sin(angle) * 6.0f * strength, 0.0f, std::cos(angle) * 6.0f * strength };
            particles.Kickup({ x, world.GroundHeight(x, z) + 0.3f, z }, out, Color{ 182, 162, 128, 140 });
        }
    }
    for (int i = 0; i < garage.Count(); ++i)
    {
        const Vehicle& vehicle = garage.At(i);
        if (vehicle.remote || std::fabs(vehicle.speed) < 0.3f) continue; // нөгөө тоглогчийнх: өөрөө нээж илгээнэ
        const int door = world.NearestDoor(vehicle.position, SpecFor(vehicle.type).radius + 2.6f);
        if (door < 0 || !world.IsGate(door) || world.IsDoorOpen(door)) continue;
        const Vector3 center = world.DoorCenter(door);
        const float ahead = (std::sin(vehicle.heading) * (center.x - vehicle.position.x) +
                             std::cos(vehicle.heading) * (center.z - vehicle.position.z)) * (vehicle.speed > 0.0f ? 1.0f : -1.0f);
        if (ahead <= 0.0f) continue; // хаалга руу явж байгаа үед л
        world.SetDoorOpen(door, true);
        if (coopGuest)
        {
            net.SendDoor(door, true);
            pendingDoor = door;
            pendingDoorTimer = 1.0f;
        }
    }
    // Хост: зочны унаа мөргөж устгасан зомбины зоосыг зочинд илгээнэ (зочин "+N" ба зоосоо авна).
    remoteRewardBuffer.clear();
    horde.TakeRemoteRewards(remoteRewardBuffer);
    for (const ZombieHorde::KillReward& reward : remoteRewardBuffer)
    {
        if (!net.SlotConnected(reward.owner)) continue;
        net.To(reward.owner);
        net.SendKillReward(reward.coins, reward.position);
    }
    UpdateSounds(dt, throttle);
    UpdateVehicleCombat(dt);

    // Дэлбэрэлт (гранат, торх, пуужин) ойрын унааг гэмтээнэ
    {
        std::vector<Vector3> blasts;
        particles.TakeExplosions(blasts);
        for (const Vector3& blast : blasts)
        {
            const float near = Vector3Distance(blast, camera.Get().position);
            if (near < 45.0f) camera.Shake(0.9f * (1.0f - near / 45.0f));
            for (int i = 0; i < garage.Count(); ++i)
            {
                const float distance = Vector3Distance(blast, garage.At(i).position);
                if (distance < 8.0f) garage.Damage(i, 70.0f * (1.0f - distance / 8.0f));
            }
        }
    }

    // Унаж яваа хэрэгсэл эвдэрвэл (морь үхвэл) буулгана; бензин дуусвал сануулна.
    if (garage.IsDriving())
    {
        const Vehicle& vehicle = garage.At(garage.Driven());
        if (vehicle.wrecked && IsHelicopter(vehicle.type) && !vehicle.crashed && (vehicle.altitude > 0.3f || vehicle.climb < -0.5f))
        {
            // Агаарт оногдсон нисдэг тэрэг: газар мөргөтөл дотор нь (сүйрвэл HelicopterCrashed буулгана)
            SetNotice("НИСДЭГ ТЭРЭГ ОНОГДЛОО — унаж байна!", 0.5f);
                Audio::Announce("heli_hit");
        }
        else if (vehicle.wrecked)
        {
            const float side = SpecFor(vehicle.type).radius + config.playerRadius + 0.3f;
            Vector3 exit = HumanoidLocalToWorld(vehicle.position, vehicle.heading, { side, 0.0f, 0.0f });
            world.ResolveHorizontal(exit, config.playerRadius, config.playerHeight, config.stepHeight);
            exit.y = world.GroundHeight(exit.x, exit.z);
            garage.Dismount();
            player.StopRiding(exit);
            SetNotice(vehicle.type == VehicleType::Horse ? "Морь үхлээ!" : std::string(SpecFor(vehicle.type).name) + " эвдэрлээ!", 3.0f); Audio::Announce(vehicle.type == VehicleType::Horse ? "horse_dead" : "vehicle_broken");
        }
        else if (SpecFor(vehicle.type).fuelRange > 0.0f && vehicle.fuel <= 0.0f && !fuelWarned)
        {
            fuelWarned = true;
            SetNotice("Бензин дууслаа! Шатахуун түгээх газарт очиж бензин хийнэ үү", 4.0f);
            Audio::Announce("fuel_out");
        }
        else if (vehicle.fuel > 0.02f)
        {
            fuelWarned = false;
        }
    }

    // Шатахуун түгээх газар: түгээгүүрийн дэргэд зогсоход бензин хийж, засварлана (зоосоор).
    if (garage.IsDriving())
    {
        const int index = garage.Driven();
        const Vehicle& vehicle = garage.At(index);
        const float dx = vehicle.position.x - 30.0f, dz = vehicle.position.z + 11.5f; // түгээгүүрүүд (Structures: GasStation)
        if (dx * dx + dz * dz < 9.0f * 9.0f && std::fabs(vehicle.speed) < 1.0f && progress.coins > 0)
        {
            const float fuel = garage.Refuel(index, 0.12f * dt);              // ~8 секундэд дүүрнэ
            const float fixed = garage.Repair(index, SpecFor(vehicle.type).maxHealth * 0.08f * dt);
            fuelCoinDebt += fuel * 60.0f + fixed * 0.5f;                      // дүүрэн сав 60, засвар 1 зоос / 2 нэгж
            if (fuelCoinDebt >= 1.0f)
            {
                const int pay = std::min(progress.coins, (int)fuelCoinDebt);
                progress.coins -= pay;
                fuelCoinDebt -= (float)pay;
            }
        }
    }

    // Шарвалт: хажуу тийш гулсаж байвал арын дугуйнаас утаа (засмал) эсвэл шороо босож, дугуй чахирна
    driftTimer += dt;
    if (driftTimer >= 0.05f)
    {
        driftTimer = 0.0f;
        for (int i = 0; i < garage.Count(); ++i)
        {
            const Vehicle& vehicle = garage.At(i);
            const float slide = std::fabs(vehicle.slip);
            if (slide < 2.2f || vehicle.type == VehicleType::Horse) continue;
            if (Vector3Distance(vehicle.position, camera.Get().position) > 120.0f) continue;
            const bool asphalt = world.SurfaceAt(vehicle.position.x, vehicle.position.z) == Surface::Asphalt;
            const float back = vehicle.type == VehicleType::Truck ? -2.4f : -1.2f;
            for (float side : { -0.85f, 0.85f })
            {
                const Vector3 wheel = HumanoidLocalToWorld(vehicle.position, vehicle.heading, { side, 0.25f, back });
                particles.Kickup(wheel, { 0.0f, 0.3f, 0.0f }, asphalt ? Color{ 205, 205, 200, 255 } : Color{ 176, 156, 120, 255 });
            }
            screechTimer -= 0.05f;
            if (asphalt && screechTimer <= 0.0f)
            {
                screechTimer = 0.3f;
                Audio::Play(Sfx::Screech, vehicle.position, std::min(1.0f, slide / 8.0f), 0.9f + 0.02f * slide);
            }
        }
    }

    // Гэмтсэн унаанаас утаа, эвдэрснээс хар утаа ба гал
    smokeTimer += dt;
    if (smokeTimer >= 0.12f)
    {
        smokeTimer = 0.0f;
        for (int i = 0; i < garage.Count(); ++i)
        {
            const Vehicle& vehicle = garage.At(i);
            if (vehicle.type == VehicleType::Horse) continue;
            const float condition = vehicle.health / SpecFor(vehicle.type).maxHealth;
            if (condition > 0.35f || Vector3Distance(vehicle.position, camera.Get().position) > 150.0f) continue;
            const Vector3 engine = HumanoidLocalToWorld(vehicle.position, vehicle.heading,
                                                        IsHelicopter(vehicle.type) ? Vector3{ 0.0f, 3.7f, 0.6f }
                                                        : Vector3{ 0.0f, vehicle.type == VehicleType::Truck ? 2.0f : 1.2f,
                                                                   vehicle.type == VehicleType::Truck ? 2.6f : 1.0f });
            const Vector2 wind = environment.Wind();
            const unsigned char grey = vehicle.wrecked ? 40 : (unsigned char)(70 + condition * 200.0f);
            particles.Kickup(engine, { wind.x * 0.8f, 1.6f, wind.y * 0.8f }, { grey, grey, grey, 255 });
            if (vehicle.wrecked)
            {
                // Гал: хөдөлгүүрийн орчноос хэдэн гэрэлтэх дөл
                for (int k = 0; k < 3; ++k)
                {
                    const Vector3 at = { engine.x + (float)GetRandomValue(-35, 35) / 100.0f, engine.y - 0.3f,
                                         engine.z + (float)GetRandomValue(-35, 35) / 100.0f };
                    particles.Flame(at, { wind.x * 0.3f, 0.8f + (float)GetRandomValue(0, 60) / 100.0f, wind.y * 0.3f },
                                    0.28f + (float)GetRandomValue(0, 15) / 100.0f, 0.45f + (float)GetRandomValue(0, 25) / 100.0f);
                }
            }
        }
    }

    // Шороон зам, хээр талаар хурдтай явахад унаа, морины ард тоос босно (бороо, цастай үед үгүй).
    dustTimer += dt;
    if (dustTimer >= 0.07f)
    {
        dustTimer = 0.0f;
        const WeatherKind weatherNow = environment.Weather();
        if (weatherNow != WeatherKind::Rain && weatherNow != WeatherKind::Snow)
        {
            for (int i = 0; i < garage.Count(); ++i)
            {
                const Vehicle& vehicle = garage.At(i);
                const float speed = std::fabs(vehicle.speed);
                if (speed < 4.0f || Vector3Distance(vehicle.position, camera.Get().position) > 120.0f) continue;
                if (IsHelicopter(vehicle.type)) continue; // (сэнсний тоос тусдаа)
                if (world.SurfaceAt(vehicle.position.x, vehicle.position.z) == Surface::Asphalt) continue;
                const float back = vehicle.speed > 0.0f ? -1.0f : 1.0f;
                const Vector3 at = { vehicle.position.x + std::sin(vehicle.heading) * back * 1.4f,
                                     vehicle.position.y + 0.3f,
                                     vehicle.position.z + std::cos(vehicle.heading) * back * 1.4f };
                const Vector2 wind = environment.Wind();
                const Color dust = vehicle.type == VehicleType::Horse ? Color{ 170, 152, 120, 255 } : Color{ 182, 162, 128, 255 };
                particles.Kickup(at, { wind.x * 0.6f, 0.0f, wind.y * 0.6f }, dust);
            }
        }
    }

    if (garage.IsDriving())
    {
        const Vehicle& vehicle = garage.At(garage.Driven());
        const VehicleSpec& spec = SpecFor(vehicle.type);
        const RideStyle style = spec.enclosed ? RideStyle::Hidden
                              : vehicle.type == VehicleType::Horse ? RideStyle::Saddle : RideStyle::Bike;
        bool reins = false;
        const Vector3 rein = garage.ReinWorld(garage.Driven(), reins);
        player.Ride(dt, vehicle.position, garage.SeatPosition(), vehicle.heading, style, rein, reins);
    }
    else if (heliPassenger >= 0)
    {
        // Нөгөө тоглогчийн нисдэг тэрэгт буудагч: нисгэгч газардаад буувал, тэрэг сүйрвэл бууна
        const Vehicle& vehicle = garage.At(heliPassenger);
        bool piloted = false;
        ForEachOtherPlayer([&](const RemoteFigure& pilot, const std::string&, int) {
            piloted = piloted || (pilot.alive && pilot.vehicle == heliPassenger && !(pilot.flags & Net::kPassenger));
        });
        const bool airborne = garage.Airborne(heliPassenger);
        if (airborne && !vehicle.wrecked) heliPassengerAir = true;
        // Сүйрлийн хүчийг тооцоход: эвдрэхээс өмнөх хурд, эвдэрснээс хойших хамгийн өндөр цэг
        if (!vehicle.wrecked)
        {
            heliPassengerSpeed = std::fabs(vehicle.speed);
            heliPassengerPeak = vehicle.position.y;
        }
        else heliPassengerPeak = std::max(heliPassengerPeak, vehicle.position.y);
        if (vehicle.wrecked && !airborne) LeaveHelicopterCrew(heliPassengerAir);
        else if (!airborne && (!piloted || battleActive)) LeaveHelicopterCrew(false);
        else
        {
            if (!airborne && !vehicle.wrecked) heliPassengerAir = false;
            float facing = vehicle.heading;
            player.Ride(dt, vehicle.position, garage.HelicopterSeat(heliPassenger, HeliSeatOf(heliPassenger, OwnWho()), facing), vehicle.heading, RideStyle::Bike);
        }
    }
    else if (gunnerVehicle >= 0)
    {
        const Vehicle& vehicle = garage.At(gunnerVehicle);
        if (vehicle.wrecked)
        {
            LeaveGunnerSeat();
            SetNotice(vehicle.type == VehicleType::Horse ? "Морь үхлээ!" : std::string(SpecFor(vehicle.type).name) + " эвдэрлээ!", 3.0f); Audio::Announce(vehicle.type == VehicleType::Horse ? "horse_dead" : "vehicle_broken");
        }
        else
        {
            const RideStyle style = vehicle.type == VehicleType::Armored ? RideStyle::Stand // (пулемётын ард зогсоно)
                                  : SpecFor(vehicle.type).enclosed ? RideStyle::Hidden
                                  : vehicle.type == VehicleType::Horse ? RideStyle::Saddle : RideStyle::Bike;
            if (vehicle.type == VehicleType::Armored)
            {
                // Пулемёт камерын харсан зүгт (загалмайн цэг рүү хошуугаа өргөнө / доошлуулна); буудагч ард нь
                const Vector3 muzzle = garage.TurretMuzzle(gunnerVehicle);
                const Vector3 target = CrosshairTarget();
                const float flat = std::max(0.5f, HorizontalDistance(muzzle, target));
                garage.AimTurret(gunnerVehicle, std::atan2(target.x - muzzle.x, target.z - muzzle.z),
                                 std::atan2(target.y - muzzle.y, flat), player.Recoil() > 0.9f);
            }
            player.Ride(dt, vehicle.position, garage.SeatWorld(gunnerVehicle, true), vehicle.heading, style);
            if (vehicle.type == VehicleType::Armored)
            {
                player.SetFacing(garage.At(gunnerVehicle).turretYaw);
                player.SetGrips(garage.TurretGrip(gunnerVehicle, 0), garage.TurretGrip(gunnerVehicle, 1));
            }
        }
    }
    else
    {
        player.Update(dt, config, world, camera.Yaw());

        // Зогсож буй унаа дундуур гарахгүй.
        Vector3 position = player.Position();
        garage.PushOut(position, config.playerRadius);
        player.SetHorizontalPosition(position.x, position.z);
    }
}

void Game::LeaveHelicopterCrew(bool hurt)
{
    if (heliPassenger < 0) return;
    const int index = heliPassenger;
    const Vehicle& heli = garage.At(index);
    heliPassenger = -1;
    heliPassengerAir = false;
    // Баруун хойд талаас бууна (нисгэгч зүүн урд хаалгаар)
    const Vector3 exit = HeliExit(heli, { { -3.0f, 0.0f, 0.5f }, { 3.0f, 0.0f, 0.5f }, { 0.0f, 0.0f, 9.5f } });
    player.StopRiding(exit);
    // Сүйрлийн хүч: унасан өндөр (сүүлд агаарт байсан хамгийн өндрөөс) ба хурдаар, амийн 70% хүртэл
    const float fall = std::max(0.0f, heliPassengerPeak - heli.position.y);
    const float severity = std::clamp(std::max(std::sqrt(2.0f * 9.8f * fall), heliPassengerSpeed) / 25.0f, 0.2f, 1.0f);
    if (hurt)
    {
        particles.Explosion(heli.position);
        SetNotice("НИСДЭГ ТЭРЭГ СҮЙРЛЭЭ!", 3.5f); Audio::Announce("heli_crash");
        player.TakeDamage(player.MaxHealth() * kTeamToughness * 0.7f * severity);
    }
    // Хамт суусан багийн гишүүд (суудал 3, 4) ч бууна
    std::vector<Soldier>& all = squad.All();
    int out = 0;
    for (int i = 0; i < (int)all.size(); ++i)
    {
        Soldier& soldier = all[(size_t)i];
        if (soldier.riding != index || soldier.guestTeam) continue;
        const float back = -1.2f - 1.8f * (float)out++;
        const Vector3 at = HeliExit(heli, { { -3.4f, 0.0f, back }, { 3.4f, 0.0f, back }, { 0.0f, 0.0f, 9.5f } });
        soldier.mover.position = at;
        soldier.riding = -1;
        soldier.boarding = false;
        soldier.seatStyle = 0;
        if (hurt && soldier.alive) squad.Damage(i, soldier.maxHealth * kTeamToughness * 0.7f * severity, "нисдэг тэрэгний осол");
    }
}

Vector3 Game::HeliExit(const Vehicle& heli, std::initializer_list<Vector3> locals) const
{
    Vector3 first = heli.position;
    bool haveFirst = false;
    for (const Vector3& local : locals)
    {
        Vector3 at = HumanoidLocalToWorld(heli.position, heli.heading, local);
        world.ResolveHorizontal(at, config.playerRadius, config.playerHeight, config.stepHeight);
        at.y = world.SurfaceHeightAt(at.x, at.z, heli.position.y + 0.6f);
        if (at.y > heli.position.y - 1.0f) return at; // тэрэгтэй ижил түвшинд (газар эсвэл дээвэр)
        if (!haveFirst)
        {
            first = at;
            haveFirst = true;
        }
    }
    return first;
}

int Game::HeliPassengerRank(int heli, int who) const
{
    // Энэ тэргэнд сууж буй, who-оос бага дугаартай зорчигчдын тоо (бүх тоглоомд ижил дарааллаар)
    int rank = heliPassenger == heli && OwnWho() < who ? 1 : 0;
    ForEachOtherPlayer([&](const RemoteFigure& other, const std::string&, int index) {
        if (index < who && other.alive && other.vehicle == heli && (other.flags & Net::kPassenger)) ++rank;
    });
    return rank;
}

int Game::HeliSeatOf(int heli, int who) const
{
    // Суудал 2: хаалга; 3, 4: эхний зорчигчийн баг; 0, 1: нисгэгчийн баг (Garage::HelicopterSeat)
    static const int seats[Net::kMaxGuests] = { 2, 5, 6, 7, 8 };
    return seats[std::min(HeliPassengerRank(heli, who), Net::kMaxGuests - 1)];
}

void Game::UpdateGuestHelicopterCrew()
{
    if (coopGuest) return;
    for (int owner = 0; owner < Net::kMaxGuests; ++owner)
    {
    const RemoteFigure& guestFigure = guests[owner].figure;
    int heli = -1, first = 0;
    if (guests[owner].active && !battleActive && guestFigure.alive && guestFigure.vehicle >= 0 && guestFigure.vehicle < garage.Count() &&
        IsHelicopter(garage.At(guestFigure.vehicle).type))
    {
        heli = guestFigure.vehicle;
        first = (guestFigure.flags & Net::kPassenger) ? 3 : 0; // зочин нисгэгч бол түүний баг хаалганд
        // Эхний зорчигчийн баг л сууна (суудал хүрэлцэхгүй): бусдын баг газар үлдэнэ (суусан бол буух хүртэл суудалдаа)
        if (first > 0 && HeliPassengerRank(heli, owner + 1) > 0 &&
            std::none_of(squad.All().begin(), squad.All().end(), [&](const Soldier& soldier) { return soldier.guestOwner == owner && soldier.riding == heli; }))
        {
            heli = -1;
        }
    }
    std::vector<Soldier>& all = squad.All();
    int out = 0;
    for (int i = 0; i < (int)all.size(); ++i)
    {
        Soldier& soldier = all[(size_t)i];
        if (soldier.guestOwner != owner || soldier.riding < 0 || soldier.riding == heli) continue;
        // Зочин нисдэг тэрэгнээс буусан (эсвэл тэрэг сүйрсэн): гишүүд нь хажууд нь бууна
        const Vehicle& vehicle = garage.At(soldier.riding);
        if (garage.Airborne(soldier.riding) && !vehicle.wrecked && heli < 0 && guestFigure.alive) continue; // газардтал
        const float along = 1.0f - 1.8f * (float)out++;
        const Vector3 at = HeliExit(vehicle, { { 3.4f, 0.0f, along }, { -3.4f, 0.0f, along }, { 0.0f, 0.0f, 9.5f } });
        soldier.mover.position = at;
        soldier.riding = -1;
        soldier.boarding = false;
        soldier.seatStyle = 0;
        if (vehicle.wrecked && soldier.alive) squad.Damage(i, soldier.maxHealth * kTeamToughness * 0.7f * std::max(0.2f, vehicle.crashSeverity > 0.0f ? vehicle.crashSeverity : 0.7f), "унааны осол");
    }
    if (heli >= 0 && !garage.At(heli).wrecked) SeatHelicopterTeam(heli, owner, first);
    }
}

void Game::BoardHelicopter(int index, int firstSlot)
{
    std::vector<Soldier>& all = squad.All();
    carGunner = -1;
    if (teamVehicle >= 0 && teamVehicle != index)
    {
        // Өөр унаанд сууж явсан гишүүд: бууна (доор нь сууж болно)
        for (Soldier& soldier : all)
        {
            if (soldier.riding != teamVehicle) continue;
            Vector3 exit = HumanoidLocalToWorld(garage.At(teamVehicle).position, garage.At(teamVehicle).heading,
                                                { SpecFor(garage.At(teamVehicle).type).radius + 0.9f, 0.0f, 0.0f });
            world.ResolveHorizontal(exit, config.playerRadius, config.playerHeight, 0.0f);
            exit.y = world.GroundHeight(exit.x, exit.z);
            soldier.mover.position = exit;
            soldier.riding = -1;
            soldier.seatStyle = 0;
        }
    }
    teamVehicle = -1;
    garage.SetEscort(-1);
    if (!garage.At(index).wrecked) SeatHelicopterTeam(index, -1, firstSlot);
}

void Game::SeatHelicopterTeam(int index, int owner, int firstSlot)
{
    std::vector<Soldier>& all = squad.All();
    const Vehicle& heli = garage.At(index);
    const bool grounded = !garage.Airborne(index);
    int slot = 0;
    for (const Soldier& soldier : all)
    {
        if (soldier.riding == index && soldier.alive && soldier.guestOwner == owner) ++slot;
    }
    int seated = 0;
    for (Soldier& soldier : all)
    {
        if (!soldier.alive || soldier.member < 0 || soldier.guestOwner != owner) continue;
        if (soldier.riding != index)
        {
            // Газардсан тэргэнд ойрын гишүүд хаалга руу нь гүйж очоод сууна (дээвэр дээр буусан бол олсоор авирна).
            // Холын нь, унасан, "энд бай" тушаалтай нь газар үлдэнэ.
            if (!grounded || soldier.downed || soldier.holding || soldier.riding >= 0 || slot >= 2 ||
                HorizontalDistance(soldier.mover.position, heli.position) > 60.0f)
            {
                soldier.boarding = false;
                continue;
            }
            float doorFacing = heli.heading;
            const Vector3 door = garage.HelicopterSeat(index, firstSlot + slot, doorFacing);
            soldier.boardPoint = { door.x, heli.position.y, door.z };
            // (бүхээгийн суудал их биеийн дотор: их биед тулж очвол хүрсэн)
            const bool reached = soldier.climbTime < 0.0f && std::fabs(soldier.mover.position.y - heli.position.y) < 1.5f &&
                                 (HorizontalDistance(soldier.mover.position, door) < 2.6f ||
                                  HorizontalDistance(soldier.mover.position, heli.position) < 5.0f);
            if (!reached)
            {
                soldier.boarding = true;
                ++slot; // (энэ суудал түүнийх)
                continue;
            }
            soldier.riding = index;
            ++slot;
        }
        if (seated >= 2) continue;
        float facing = heli.heading;
        const Vector3 seat = garage.HelicopterSeat(index, firstSlot + seated++, facing);
        soldier.boarding = false;
        soldier.seat = seat;
        soldier.seatHeading = facing;
        soldier.mover.position = { seat.x, seat.y - 0.9f, seat.z };
        if (soldier.aimHold <= 0.0f) soldier.mover.facing = facing;
        soldier.hasRein = false;
        soldier.seatStyle = 1; // хаалган дээр сууж харагдана, буудна
    }
}

void Game::HelicopterCrashed(int index)
{
    const Vehicle& heli = garage.At(index);
    const Vector3 at = heli.position;
    particles.Explosion(at);
    particles.Explosion(Vector3Add(at, { 0.0f, 2.0f, 2.0f }));
    horde.Explode(at, 9.0f, 900.0f);
    barrels.Blast(at, 9.0f);
    SetNotice("НИСДЭГ ТЭРЭГ СҮЙРЛЭЭ!", 3.5f); Audio::Announce("heli_crash");
    TraceLog(LOG_INFO, "VEHICLES: helicopter %d crashed at (%.0f, %.0f) driven %d", index, at.x, at.z, garage.Driven());
    if (garage.Driven() == index)
    {
        const Vector3 exit = HeliExit(heli, { { 2.8f, 0.0f, 1.6f }, { -2.8f, 0.0f, 1.6f } });
        garage.Dismount();
        player.StopRiding(exit);
        player.TakeDamage(player.MaxHealth() * kTeamToughness * 0.7f * heli.crashSeverity); // өндөр, хурдаас: амийн 70% хүртэл
    }
    std::vector<Soldier>& all = squad.All();
    int thrown = 0;
    for (int i = 0; i < (int)all.size(); ++i)
    {
        Soldier& soldier = all[(size_t)i];
        if (soldier.riding != index) continue;
        // Их биеэс хоёр тийш шидэгдэнэ (сүйрсэн тэрэг дээр зогсохгүй)
        const float side = thrown % 2 == 0 ? 3.4f : -3.4f;
        const float along = 1.5f - 2.0f * (float)(thrown / 2);
        ++thrown;
        const Vector3 out = HeliExit(heli, { { side, 0.0f, along }, { -side, 0.0f, along } });
        soldier.mover.position = out;
        soldier.riding = -1;
        soldier.seatStyle = 0;
        squad.Damage(i, soldier.maxHealth * kTeamToughness * 0.7f * heli.crashSeverity, "нисдэг тэрэгний осол");
    }
}

void Game::UpdateTeamRiding(float dt)
{
    std::vector<Soldier>& all = squad.All();
    for (Soldier& soldier : all) soldier.turret = false; // (хуягт машины буудагчийг доор дахин тавина)
    if (options.heliRoof)
    {
        // Туршилт: багийнхны байдал (олс руу явж, авирч, сууж байгаа эсэх)
        heliRoofLog -= dt;
        for (size_t i = 0; i < all.size() && heliRoofLog <= 0.0f; ++i)
        {
            const Soldier& s = all[i];
            if (s.member < 0) continue;
            TraceLog(LOG_INFO, "TEST: member %d at (%.1f, %.1f, %.1f) boarding %d riding %d climbing %d passage %d", s.member,
                     s.mover.position.x, s.mover.position.y, s.mover.position.z, s.boarding ? 1 : 0, s.riding, s.climbTime >= 0.0f ? 1 : 0,
                     s.levelPassage);
        }
        if (heliRoofLog <= 0.0f) heliRoofLog = 2.0f;
    }

    if (options.screenshotPath && std::getenv("ZM_TRACE_SQUAD"))
    {
        // Туршилт: цэрэг бүрийн байрлал, зүг, хурд кадр бүрээр (чичиргээ хайх)
        for (const Soldier& s : all)
        {
            TraceLog(LOG_INFO, "SQ %d %.3f %.3f %.3f face %.3f speed %.2f aim %.2f detour %.2f path %d/%d player %.2f %.2f", (int)s.id,
                     s.mover.position.x, s.mover.position.y, s.mover.position.z, s.mover.facing, s.speed, s.aimPose, s.mover.detourTimer,
                     s.pathIndex, (int)s.path.size(), player.Position().x, player.Position().z);
        }
    }

    // Үхсэн гишүүн унаанаас унана.
    for (Soldier& soldier : all)
    {
        if (!soldier.alive && (soldier.riding >= 0 || soldier.boarding))
        {
            soldier.riding = -1;
            soldier.boarding = false;
            soldier.seatStyle = 0;
        }
    }

    // Нисдэг тэрэг: баг бүхэлдээ нэг тэргэнд (хаалганы буудагч), дагах өөр унаагүй
    UpdateGuestHelicopterCrew();
    if (garage.IsDriving() && IsHelicopter(garage.At(garage.Driven()).type))
    {
        BoardHelicopter(garage.Driven(), 0);
        return;
    }
    if (heliPassenger >= 0)
    {
        BoardHelicopter(heliPassenger, 3); // нөгөө тоглогчийн тэргэнд: арын суудлууд
        return;
    }

    // Тоглогч буудагчийн суудалд: AI жолооч жолоодно, бусад гишүүд бууж явганаар дагана (дагах унаа ганцхан).
    if (gunnerVehicle >= 0)
    {
        const bool driverOk = carDriver >= 0 && carDriver < (int)all.size() && all[(size_t)carDriver].alive &&
                              !garage.At(gunnerVehicle).wrecked;
        if (!driverOk)
        {
            LeaveGunnerSeat();
            SetNotice("Жолооч унаснаас унаанаас буулаа", 2.5f);
            Audio::Announce("driver_down");
            return;
        }
        int slot = 0;
        for (size_t i = 0; i < all.size(); ++i)
        {
            Soldier& soldier = all[i];
            if ((int)i == carDriver || soldier.riding < 0) continue;
            const Vehicle& other = garage.At(soldier.riding);
            const float side = SpecFor(other.type).radius + 0.9f;
            Vector3 exit = HumanoidLocalToWorld(other.position, other.heading, { -side, 0.0f, slot++ == 0 ? 0.9f : -0.9f });
            world.ResolveHorizontal(exit, config.playerRadius, config.playerHeight, 0.0f);
            exit.y = world.GroundHeight(exit.x, exit.z);
            soldier.mover.position = exit;
            soldier.riding = -1;
            soldier.boarding = false;
            soldier.seatStyle = 0;
        }
        teamVehicle = -1;
        const Vehicle& vehicle = garage.At(gunnerVehicle);
        Soldier& driver = all[(size_t)carDriver];
        if (driver.riding != gunnerVehicle &&
            (HorizontalDistance(driver.mover.position, vehicle.position) > SpecFor(vehicle.type).radius + 1.6f || driver.climbTime >= 0.0f))
        {
            // (хуягт машин: буудагч болсон тоглогчийн жолооч эхлээд машины дэргэд гүйж очно; машин хүлээнэ)
            driver.boarding = true;
            driver.boardPoint = vehicle.position;
            garage.SetEscort(gunnerVehicle);
            garage.SetEscortInput(0.0f, 0.0f);
            return;
        }
        driver.riding = gunnerVehicle;
        driver.boarding = false;
        driver.mover.position = vehicle.position;
        driver.mover.facing = vehicle.heading;
        driver.seatHeading = vehicle.heading;
        driver.seat = garage.SeatWorld(gunnerVehicle, false);
        bool reins = false;
        driver.rein = garage.ReinWorld(gunnerVehicle, reins);
        driver.hasRein = reins;
        driver.seatStyle = SpecFor(vehicle.type).enclosed ? 3 : vehicle.type == VehicleType::Horse ? 2 : 1;
        DriveForGunner(dt);
        return;
    }

    // Тоглогч жолоодож байна: хамгийн ойрын нэг гишүүн тоглогчийн унаанд буудагчаар сууна.
    if (garage.IsDriving() && !coopGuest)
    {
        const int driven = garage.Driven();
        if (carGunner >= 0 && (carGunner >= (int)all.size() || !all[(size_t)carGunner].alive ||
                               (all[(size_t)carGunner].riding != driven && !all[(size_t)carGunner].boarding)))
        {
            carGunner = -1;
        }
        if (carGunner < 0)
        {
            // (хуягт машины пулемётод холоос ч гүйж ирнэ: зөвхөн тэнд буудагч хэрэгтэй)
            const bool armored = garage.At(driven).type == VehicleType::Armored;
            float best = armored ? 80.0f : 15.0f;
            for (size_t i = 0; i < all.size(); ++i)
            {
                const Soldier& soldier = all[i];
                if (!soldier.alive || soldier.member < 0 || soldier.guestTeam || soldier.holding || soldier.riding >= 0) continue;
                const float d = HorizontalDistance(soldier.mover.position, garage.At(driven).position);
                if (d < best)
                {
                    best = d;
                    carGunner = (int)i;
                }
            }
        }
        if (carGunner >= 0 && all[(size_t)carGunner].riding != driven)
        {
            // Унааны дэргэд гүйж очоод сууна (унаа зогссон үед); хол хоцорвол болино (бусадтай хамт дагана)
            const Vehicle& vehicle = garage.At(driven);
            Soldier& gunner = all[(size_t)carGunner];
            const float distance = HorizontalDistance(gunner.mover.position, vehicle.position);
            if (distance > (vehicle.type == VehicleType::Armored ? 90.0f : 30.0f))
            {
                gunner.boarding = false;
                carGunner = -1;
            }
            else if (distance > SpecFor(vehicle.type).radius + 1.3f || std::fabs(vehicle.speed) > 3.0f || gunner.climbTime >= 0.0f)
            {
                gunner.boarding = true;
                gunner.boardPoint = vehicle.position;
            }
            else
            {
                gunner.boarding = false;
                gunner.riding = driven;
                SetNotice(std::string(TeamMemberName(gunner.member)) + " буудагчаар суулаа. Жолоо солих: Tab", 3.0f);
            Audio::Announce(TextFormat("gunner_seated_%d", std::clamp(gunner.member, 0, 2)));
            }
        }
        if (carGunner >= 0 && all[(size_t)carGunner].riding == driven)
        {
            const Vehicle& vehicle = garage.At(driven);
            Soldier& gunner = all[(size_t)carGunner];
            gunner.riding = driven;
            gunner.boarding = false;
            gunner.mover.position = vehicle.position;
            gunner.mover.facing = vehicle.heading;
            gunner.seatHeading = vehicle.heading;
            gunner.seat = garage.SeatWorld(driven, true);
            gunner.hasRein = false;
            gunner.seatStyle = vehicle.type == VehicleType::Armored ? 6 // пулемётын ард зогсоно (харагдана)
                             : SpecFor(vehicle.type).enclosed ? 5
                             : vehicle.type == VehicleType::Horse ? 2
                             : vehicle.type == VehicleType::Trike ? 4 : 1;
            gunner.turret = vehicle.type == VehicleType::Armored;
            if (gunner.turret)
            {
                // Хамгийн ойрын зомби руу хошуугаа чиглүүлнэ (буудагч ард нь пулемётын зүгт)
                float pitch = 0.0f;
                const Vector3 muzzle = garage.TurretMuzzle(driven);
                const int zombie = horde.Nearest(muzzle, 160.0f);
                if (zombie >= 0)
                {
                    const Vector3 chest = horde.At(zombie).Chest();
                    pitch = std::atan2(chest.y - muzzle.y, std::max(0.5f, HorizontalDistance(muzzle, chest)));
                }
                garage.AimTurret(driven, gunner.mover.facing, pitch, gunner.recoil > 0.9f);
                gunner.turretMuzzle = garage.TurretMuzzle(driven);
                gunner.turretHeading = vehicle.heading;
                gunner.seatHeading = garage.At(driven).turretYaw;
                gunner.seat = garage.SeatWorld(driven, true);
                gunner.turretGrips[0] = garage.TurretGrip(driven, 0);
                gunner.turretGrips[1] = garage.TurretGrip(driven, 1);
            }
        }
    }
    else
    {
        carGunner = -1;
    }

    const bool teamWrecked = teamVehicle >= 0 && garage.At(teamVehicle).wrecked;
    if (!garage.IsDriving() || teamWrecked)
    {
        // Тоглогч буусан (эсвэл багийн унаа эвдэрсэн): гишүүд хэрэгслийнхээ хажууд бууна.
        int slot = 0;
        for (Soldier& soldier : all)
        {
            if (soldier.guestTeam) continue; // (зочны багийг UpdateGuestHelicopterCrew)
            if (soldier.riding >= 0)
            {
                const Vehicle& vehicle = garage.At(soldier.riding);
                const float side = SpecFor(vehicle.type).radius + 0.9f;
                Vector3 exit = HumanoidLocalToWorld(vehicle.position, vehicle.heading,
                                                    { -side, 0.0f, slot == 0 ? 0.9f : -0.9f });
                world.ResolveHorizontal(exit, config.playerRadius, config.playerHeight, 0.0f);
                exit.y = world.GroundHeight(exit.x, exit.z);
                if (IsHelicopter(vehicle.type))
                {
                    const float along = slot == 0 ? 0.9f : -0.9f - 1.8f * (float)(slot - 1);
                    exit = HeliExit(vehicle, { { -3.2f, 0.0f, along }, { 3.2f, 0.0f, along }, { 0.0f, 0.0f, 9.5f } });
                }
                soldier.mover.position = exit;
                ++slot;
            }
            soldier.riding = -1;
            soldier.boarding = false;
            soldier.seatStyle = 0;
        }
        teamVehicle = -1;
        garage.SetEscort(-1);
        return;
    }

    // --- Тоглогч унаа унаж яваа ---
    if (teamVehicle < 0)
    {
        // Амьд гишүүдэд хамгийн ойр, сул хэрэгслийг сонгоно (хоёулаа нэг хэрэгсэлд сууна).
        const Soldier* reference = nullptr;
        for (const Soldier& soldier : all)
        {
            if (soldier.alive && soldier.member >= 0 && !soldier.guestTeam && !soldier.holding && !reference &&
                &soldier - all.data() != carGunner)
            {
                reference = &soldier;
            }
        }
        if (!reference)
        {
            return;
        }

        float best = kTeamVehicleRange;
        for (int i = 0; i < garage.Count(); ++i)
        {
            const float distance = HorizontalDistance(reference->mover.position, garage.At(i).position);
            // (нисдэг тэргийг AI жолоодохгүй: тоглогч өөрөө нисгэнэ, баг нь хаалганы буудагчаар сууна)
            if (i != garage.Driven() && !garage.At(i).occupied && !garage.At(i).wrecked && !IsHelicopter(garage.At(i).type) &&
                distance < best)
            {
                best = distance;
                teamVehicle = i;
            }
        }
        if (teamVehicle < 0)
        {
            return; // ойролцоо хэрэгсэл алга: урьдын адил явганаар дагана
        }
        teamBoardTimer = 0.0f;
        escortStuck = 0.0f;
    }

    const Vehicle& vehicle = garage.At(teamVehicle);
    const VehicleSpec& spec = SpecFor(vehicle.type);
    teamBoardTimer += dt;

    int aboard = 0, waiting = 0;
    for (Soldier& soldier : all)
    {
        if (!soldier.alive || soldier.member < 0 || soldier.holding || soldier.guestTeam || &soldier - all.data() == carGunner)
        {
            continue; // "энд бай" тушаалтай гишүүн байрандаа үлдэнэ; зочны багийнхан зочноо дагана; буудагч тоглогчтой
        }
        if (soldier.riding < 0)
        {
            soldier.boardPoint = vehicle.position;
            const bool reached = HorizontalDistance(soldier.mover.position, vehicle.position) < spec.radius + 1.3f;
            if (reached || teamBoardTimer > kTeamBoardTime)
            {
                soldier.riding = teamVehicle;
                soldier.boarding = false;
            }
            else
            {
                soldier.boarding = true;
                ++waiting;
            }
        }
        if (soldier.riding >= 0)
        {
            // Эхний гишүүн жолооч, дараагийнх нь зорчигч: сундлах, жолоочийн эсрэг талын суудал, тэвш.
            const bool passenger = aboard > 0;
            soldier.mover.position = vehicle.position;
            soldier.mover.facing = vehicle.heading;
            soldier.seatHeading = vehicle.heading;
            soldier.seat = garage.SeatWorld(teamVehicle, passenger);
            // Жолооч л жолоо барина (сундлагч, тэвшинд суугч барихгүй).
            bool reins = false;
            soldier.rein = garage.ReinWorld(teamVehicle, reins);
            soldier.hasRein = reins && !passenger;
            soldier.seatStyle = spec.enclosed ? 3
                              : vehicle.type == VehicleType::Horse ? 2
                              : vehicle.type == VehicleType::Trike && passenger ? 4 : 1;
            ++aboard;
        }
    }

    if (aboard == 0 && waiting == 0)
    {
        teamVehicle = -1; // гишүүд бүгд үхсэн
        garage.SetEscort(-1);
        return;
    }
    if (waiting > 0)
    {
        garage.SetEscort(-1); // бүгд суутал хүлээнэ
        return;
    }

    // --- Жолоодлого: тоглогчийн хэрэгслийг зай барин дагана ---
    garage.SetEscort(teamVehicle);
    const Vehicle& lead = garage.At(garage.Driven());
    const float dx = lead.position.x - vehicle.position.x, dz = lead.position.z - vehicle.position.z;
    const float distance = std::sqrt(dx * dx + dz * dz);
    const float gap = SpecFor(lead.type).radius + spec.radius + 5.0f;
    const float turn = std::remainder(std::atan2(dx, dz) - vehicle.heading, 2.0f * PI);

    float throttle = 0.0f;
    if (distance > gap + 6.0f) throttle = 1.0f;
    else if (distance > gap) throttle = lead.speed > vehicle.speed ? 0.6f : 0.0f;
    else if (vehicle.speed > 1.0f) throttle = -1.0f; // хэт ойртсон: тоормослоно
    if (std::fabs(turn) > 1.2f && vehicle.speed > 5.0f)
    {
        throttle = 0.0f; // огцом эргэхийн өмнө хурдаа хасна
    }
    garage.SetEscortInput(throttle, std::clamp(-turn * 2.5f, -1.0f, 1.0f));

    // Гацсан (хашаа, байшин мөргөсөн) эсвэл хэт хоцорсон бол тоглогчийн хэрэгслийн ард шилжинэ:
    // гишүүд зам хайдаггүй тул энэ нь баталгаа болно.
    escortStuck = distance > gap + 6.0f && std::fabs(vehicle.speed) < 1.0f ? escortStuck + dt : 0.0f;
    if (escortStuck > 3.0f || distance > 110.0f)
    {
        escortStuck = 0.0f;
        Vector3 place = HumanoidLocalToWorld(lead.position, lead.heading, { 0.0f, 0.0f, -(gap + 2.0f) });
        world.ResolveHorizontal(place, spec.radius, 1.6f, 0.3f);
        place.y = world.GroundHeight(place.x, place.z);
        garage.Place(teamVehicle, place, lead.heading);
    }
}

void Game::AimAssist(float dt)
{
    const Camera3D& view = camera.Get();
    const Vector3 forward = Vector3Normalize(Vector3Subtract(view.target, view.position));
    const float cone = std::cos(26.0f * DEG2RAD); // загалмайгаас ийм өнцгийн доторх зомбийг л сонгоно

    // Загалмайд хамгийн ойр (өнцгөөр), харагдаж буй зомби; ойрынх нь бага зэрэг давуу.
    int best = -1;
    float bestScore = 1e9f;
    Vector3 bestDirection = forward;
    for (int i = 0; i < horde.Count(); ++i)
    {
        const Zombie& zombie = horde.At(i);
        if (!zombie.IsAlive())
        {
            continue;
        }
        const Vector3 toZombie = Vector3Subtract(zombie.Chest(), view.position);
        const float distance = Vector3Length(toZombie);
        if (distance < 2.0f || distance > 75.0f)
        {
            continue;
        }
        const Vector3 direction = Vector3Scale(toZombie, 1.0f / distance);
        const float alignment = Vector3DotProduct(forward, direction);
        if (alignment < cone)
        {
            continue;
        }
        const float score = std::acos(std::min(1.0f, alignment)) + distance * 0.003f;
        if (score < bestScore && world.RayDistance({ view.position, direction }, distance) >= distance - 0.6f)
        {
            best = i;
            bestScore = score;
            bestDirection = direction;
        }
    }
    if (best < 0)
    {
        return;
    }

    // Камерын эргэлт: yaw нь +Z-ээс, pitch эерэг үед доош харна.
    const float wantedYaw = std::atan2(bestDirection.x, bestDirection.z);
    const float wantedPitch = -std::asin(std::clamp(bestDirection.y, -1.0f, 1.0f));
    const float pull = 1.0f - std::exp(-7.0f * dt);
    camera.AddView(std::remainder(wantedYaw - camera.Yaw(), 2.0f * PI) * pull, (wantedPitch - camera.Pitch()) * pull);
}

void Game::WarmUpRendering()
{
    const double started = GetTime();
    RenderTexture2D target = LoadRenderTexture(256, 256);
    if (target.id == 0) return;
    Camera3D view = {};
    view.position = { 0.0f, 3.0f, -9.0f };
    view.target = { 0.0f, 1.0f, 0.0f };
    view.up = { 0.0f, 1.0f, 0.0f };
    view.fovy = 50.0f;
    view.projection = CAMERA_PERSPECTIVE;
    BeginTextureMode(target);
    ClearBackground(BLACK);
    BeginMode3D(view);
    environment.Begin(view);
    // Бүх унаа (байрлалаас үл хамааран), морь, газар
    garage.Draw(view.position, 1e9f, &environment.PropMaterial());
    world.Draw(view, environment.GetMaterial(), environment.TerrainMaterial(), environment.DetailMaterial(), config.detailDistance,
               environment.ShadowsEnabled());
    // Дүр бүр: ойрын ба холын (хөнгөн) хувилбар, барих зэвсэг бүр
    const HeldItem items[] = { HeldItem::Rifle, HeldItem::Sniper, HeldItem::Pistol, HeldItem::Shotgun, HeldItem::Knife,
                               HeldItem::Grenade, HeldItem::Launcher };
    for (int model = 0; model < kCharacterCount; ++model)
    {
        HumanoidLook look = TeamMemberLook(0, 0);
        look.model = model;
        for (const bool light : { false, true })
        {
            look.lowDetail = light;
            look.held = items[model % 7];
            HumanoidPose pose = MakeSoldierPose(0.0f, 0.0f, true, 0.0f, 0.0f, look.held);
            DrawHumanoid({ 0.0f, 0.0f, 0.0f }, 0.0f, 1.0f, pose, look, true);
        }
    }
    for (const HeldItem item : items)
    {
        HumanoidLook look = TeamMemberLook(0, 0);
        look.model = -1; // кодоор үүсгэсэн дүрс ба зэвсгийн загварууд
        look.held = item;
        HumanoidPose pose = MakeSoldierPose(0.0f, 0.0f, true, 0.0f, 0.0f, item);
        DrawHumanoid({ 0.0f, 0.0f, 0.0f }, 0.0f, 1.0f, pose, look, true);
    }
    environment.End();
    EndMode3D();
    EndTextureMode();
    rlDrawRenderBatchActive();
    UnloadRenderTexture(target);
    TraceLog(LOG_INFO, "MISSION: rendering warm-up %.0f ms", (GetTime() - started) * 1000.0);
}

void Game::UpdateRenderScale(float dt)
{
    if (options.renderScale > 0.0f)
    {
        renderScale = std::clamp(options.renderScale, 0.5f, 1.0f); // туршилт: тогтмол
        return;
    }
    if (options.screenshotPath) return;
    scaleTime += std::min(dt, 0.25f);
    ++scaleFrames;
    if (scaleTime < 1.5f) return;
    const float fps = (float)scaleFrames / scaleTime;
    scaleTime = 0.0f;
    scaleFrames = 0;
    // Зорилт: утсанд 30, компьютерт 45 FPS. Бага бол нягтралыг 10%-аар бууруулж (55% хүртэл), хангалттай их бол
    // аажим (5%) өсгөнө: хэлбэлзэхгүй.
    const float target = InTouchMode() ? 30.0f : 45.0f;
    // Цөөн тогтмол шат (100 / 85 / 70%), хоцролттой: 2 удаа дараалан удаан бол буурна, 4 удаа дараалан хурдан бол өснө.
    // Өмнө нь 1.5 с тутам 5-10%-иар өсч буурч, сценийн зураг дахин үүсгэх бүрт гацаж, 55% хүртэл бүдгэрдэг байв.
    static const float kLevels[] = { 1.0f, 0.85f, 0.7f };
    int level = 0;
    for (int i = 0; i < 3; ++i)
    {
        if (std::fabs(renderScale - kLevels[i]) < std::fabs(renderScale - kLevels[level])) level = i;
    }
    if (fps < target - 3.0f)
    {
        ++scaleSlowWindows;
        scaleFastWindows = 0;
    }
    else if (fps > target + 10.0f)
    {
        ++scaleFastWindows;
        scaleSlowWindows = 0;
    }
    else
    {
        scaleSlowWindows = scaleFastWindows = 0;
    }
    if (scaleSlowWindows >= 2 && level < 2)
    {
        ++level;
        scaleSlowWindows = 0;
    }
    else if (scaleFastWindows >= 4 && level > 0)
    {
        --level;
        scaleFastWindows = 0;
    }
    const float before = renderScale;
    renderScale = kLevels[level];
    if (renderScale != before) TraceLog(LOG_INFO, "PERF: %.1f fps, render scale %.0f%%", fps, renderScale * 100.0f);
}

void Game::WatchPerformance(float dt)
{
    // Удаан компьютер: 4 секундын дундаж 20 FPS-ээс бага бол графикийг нэг шат бууруулна (сүүдэр, эффект).
    if (options.screenshotPath || environment.Quality() == 0) return;
    perfTime += std::min(dt, 0.5f);
    ++perfFrames;
    if (perfTime < 4.0f) return;
    const float fps = (float)perfFrames / perfTime;
    perfTime = 0.0f;
    perfFrames = 0;
    if (fps >= 20.0f || renderScale > 0.71f) return; // эхлээд нягтралыг бууруулна (UpdateRenderScale, доод шат 70%)
    progress.graphics = environment.Quality() - 1;
    progress.graphicsAuto = false; // энэ төхөөрөмжид хэт хүнд байсан: дахин автоматаар өсгөхгүй
    environment.SetQuality(progress.graphics);
    Save();
    TraceLog(LOG_WARNING, "PERF: %.1f fps, graphics lowered to %d", fps, progress.graphics);
    SetNotice(progress.graphics == 1 ? "Тоглоом удаан байна: график ДУНД болголоо" : "Тоглоом удаан байна: график БАГА болголоо", 4.0f);
}

void Game::AdvanceDay(float dt)
{
    dayClock = std::fmod(dayClock + dt, kDayLength);
    if (options.dayTime >= 0.0f) dayClock = options.dayTime * kDayLength; // туршилт
    const Vector3 viewPosition = camera.Get().position;
    environment.SetGroundLevel(world.GroundHeight(viewPosition.x, viewPosition.z)); // намхан газрын манан
    environment.Update(dt);
    UpdateRenderScale(dt);
    WatchPerformance(dt);
    environment.SetTimeOfDay(dayClock / kDayLength);
    const bool isNight = environment.Night() > 0.5f;
    if (isNight != wasNight && state == GameState::Playing)
    {
        recruitNotice = isNight ? "ШӨНӨ БОЛЛОО — болгоомжтой" : "ҮҮР ЦАЙЛАА";
        Audio::Announce(isNight ? "night" : "dawn");
        recruitNoticeTimer = 2.5f;
    }
    wasNight = isNight;
}

void Game::UpdateMission(float dt)
{
    // Даалгаврын баннер, аймгийн танилцуулга (зочин, зогссон үед ч хөдөлнө); танилцуулгыг дурын товчоор хаана
    // (утсан дээр: дэлгэцийн аль ч хэсэгт хүрэхэд; төв хэсэгт хүрэхэд камер эргүүлэх гэж ойлгогдоод хаагддаггүй байв)
    if (mission.BriefingOpen() && (GetKeyPressed() != 0 || InMousePressed(MOUSE_BUTTON_LEFT) || InAnyTap())) mission.DismissBriefing();
    mission.UpdatePresentation(dt, player.Position());
    switch (mission.TakeBannerSound())
    {
    case 1: Audio::Play(Sfx::Marker, player.Position(), 0.9f, 0.7f); break;   // шинэ даалгавар: намхан "тик"
    case 2: Audio::Play(Sfx::Headshot, player.Position(), 0.7f, 0.85f); break; // биеллээ: "дин"
    default: break;
    }

    // Зэрэг ахисан (үе давсан, тулаанд ялсан: сервер XP нэмсэн)
    if (Account::SignedIn())
    {
        const int rank = Account::Rank();
        if (shownRank > 0 && rank > shownRank)
        {
            int stars = 0;
            const char* title = RankTitle(rank, stars);
            SetNotice(TextFormat("ЗЭРЭГ АХИЛАА!  %s · %d-р зэрэг", title, rank), 4.0f);
            Audio::Announce("rank_up");
        }
        shownRank = rank;
    }
    // 1-р дайчны дүр (өөрийн ба зочдын баг)
    squad.SetLeaderSkin(progress.leaderSkin);
    for (int i = 0; i < Net::kMaxGuests; ++i) squad.SetGuestLeaderSkin(i, guests[i].figure.skin);
    navigator.Update(world, player.Position(), dt);
    if (navigator.TakeArrived()) SetNotice("ОЧИХ ГАЗАРТАА ХҮРЛЭЭ", 2.5f);
    HandleSettingsInput();
    AdvanceDay(dt);

    // Ухрах (газрын зураг руу): утасны "УХРАХ" товч. Компьютер дээр тоглоомын цэсний "Газрын зураг".
    if (InTouchMode() && InKeyPressed(KEY_END))
    {
        ReturnToMap();
        return;
    }

    UpdateCoopMission(dt);
    UpdateBattle(dt);
    if (state != GameState::Playing) return; // тулаан дуусч газрын зураг руу буцсан (эсвэл шинэ хост болсон)
    UpdateVehicles(dt);
    UpdateVehicleBlockers(); // зогсож буй унаа: явган хүн, зомби дундуур нь гарахгүй
    UpdateTeamRiding(dt);
    world.UpdateDoors(dt);
    world.UpdateDebris(dt); // нурсан хашаа унаж, хэлтэрхий нисэнэ
    {
        PROFILE_SCOPE("world stream");
        world.Stream(player.Position()); // явах тусам урд талын газрыг бага багаар үүсгэнэ
        world.UpdateScenery(camera.Get().position); // ойрын мод, торх: текстуртай загвар
    }

    const bool enclosed = garage.IsDriving() && SpecFor(garage.At(garage.Driven()).type).enclosed;
    const float cameraExtra = garage.IsDriving() ? SpecFor(garage.At(garage.Driven()).type).cameraExtra
                            : heliPassenger >= 0 ? SpecFor(garage.At(heliPassenger).type).cameraExtra : 0.0f;
    // Зочин: өөрийн AI гишүүд рүү шилжих, "энд бай" (хост тооцоолдог тул хүсэлт илгээнэ)
    if (coopGuest) GuestTeamInput();
    // H: "Энд бай" — удирдаж буй гишүүнийг тэмдэглэнэ; өөр гишүүн рүү (Tab) шилжихэд тэр байрандаа үлдэж байлдана.
    if (InKeyPressed(KEY_H) && !coopGuest && RideVehicle() < 0)
    {
        holdMark[activeMember] = !holdMark[activeMember];
        if (holdMark[activeMember]) ChatterPlayer(VoiceLine::Hold, true);
        SetNotice(holdMark[activeMember] ? "ЭНД БАЙНА — өөр гишүүн рүү шилжинэ үү (Tab)" : "ЭНД БАЙХ ТУШААЛ ЦУЦЛАГДЛАА", 2.5f);
    }
    // G: бүгд над руу (байлдахаа түр больж гүйж ирнэ). B: загалмайн доорх зомби руу бүгд буудна.
    if (InKeyPressed(KEY_G) && !coopGuest)
    {
        squad.Regroup(6.0f);
        for (bool& mark : holdMark) mark = false;
        ChatterNearest(VoiceLine::Follow, player.Position(), true);
        SetNotice("БҮГД НАДАД ИР!", 1.8f);
    }
    if (InKeyPressed(KEY_B) && !coopGuest)
    {
        const Camera3D& cam = camera.Get();
        const Vector3 toTarget = Vector3Subtract(cam.target, cam.position);
        const float length = Vector3Length(toTarget);
        const Ray ray = { cam.position, Vector3Scale(toTarget, 1.0f / length) };
        const float wall = world.RayDistance(ray, length + 200.0f);
        ZombieHit hit = horde.Raycast(ray, length * 0.9f, wall);
        int target = hit.index;
        if (target < 0) target = horde.NearestInFront(player.Position(), camera.Yaw(), 40.0f); // тэр зүгийн ойрынх
        if (target >= 0)
        {
            squad.Focus(horde.At(target).id, 12.0f);
            ChatterNearest(VoiceLine::Fire, player.Position(), true);
            SetNotice("БАЙГ ОНИЛ: бүгд тэр зомби руу!", 1.8f);
        }
        else
        {
            SetNotice("Загалмайн доор зомби алга", 1.5f);
        }
    }
    // Tab: дараагийн амьд гишүүн рүү шилжинэ (F1-F3 нь хөтчийн тусламж, хайлттай давхцдаг тул хэрэглэхгүй).
    const bool testSwap = options.screenshotPath && options.swapFrame > 0 && missionFrame == options.swapFrame;
    if ((InKeyPressed(KEY_TAB) || testSwap) && !coopGuest)
    {
        for (int step = 1; step < kTeamSize; ++step)
        {
            if (SwitchMember((activeMember + step) % kTeamSize, false)) break;
        }
    }
    // Утас: багийн картыг товшиход тэр гишүүн рүү (картууд дотооддоо F1-F3 виртуал товч илгээдэг).
    for (int member = 0; member < kTeamSize && InTouchMode() && !coopGuest; ++member)
    {
        if (InKeyPressed(KEY_F1 + member)) SwitchMember(member, false);
    }

    const bool forceAim = options.screenshotPath && options.scope; // туршилтын горим
    // Онилгоо: баруун товч дарахад асч, дахин дарахад унтарна (утасны "ОНИЛОХ" товч ч мөн адил).
    // Мэргэн буудагч (дурантай): дарах бүрд 1x дуран -> 2x дуран -> хаах
    const bool sniperScope = arsenal.Current() == WeaponType::Sniper && !garage.IsDriving();
    if (!InTouchMode() && !paused && IsMouseButtonPressed(MOUSE_BUTTON_RIGHT))
    {
        if (sniperScope && aimToggled && scopeZoom == 1) scopeZoom = 2;
        else
        {
            aimToggled = !aimToggled;
            scopeZoom = 1;
        }
    }
    if (enclosed || player.IsTraversing()) aimToggled = false;
    if (!aimToggled || !sniperScope) scopeZoom = 1;
    camera.SetScopeZoom(InTouchMode() ? InScopeZoom() : scopeZoom);
    const bool aimInput = InTouchMode() ? InMouseDown(MOUSE_BUTTON_RIGHT) : aimToggled;
    const bool aiming = (aimInput || forceAim) && !enclosed;
    // Мэргэн буудагч дурантай буугаараа шагайхад дуран хараа гарна (явган үед).
    const bool scoped = aiming && arsenal.Current() == WeaponType::Sniper && !garage.IsDriving();
    const bool firearm = arsenal.Current() != WeaponType::Knife && arsenal.Current() != WeaponType::Grenade;
    // Автомат онилгоог асаах / унтраах (утасны "АВТО ОНИЛГОО" товч): сонголт хадгалагдана.
    if (InTouchMode() && (InKeyPressed(KEY_T)))
    {
        config.touchAimAssist = !config.touchAimAssist;
        progress.aimAssist = config.touchAimAssist;
        recruitNotice = config.touchAimAssist ? "АВТО ОНИЛГОО АСЛАА" : "АВТО ОНИЛГОО УНТАРЛАА — өөрөө онилно";
        recruitNoticeTimer = 1.8f;
        Save();
    }
    if (config.touchAimAssist && InTouchMode() && !enclosed && firearm && (aiming || InMouseDown(MOUSE_BUTTON_LEFT)))
    {
        AimAssist(dt);
    }
    // --- Аймгийн төв: орох үед нэр, статусыг харуулна ---
    {
        const bool nowInTown = world.CityActive() || InTown(player.Position().x, player.Position().z);
        if (nowInTown && !inTown && state == GameState::Playing)
        {
            bool city = false;
            const char* town = TownName(provinceIndex, city);
            SetNotice(city ? TextFormat("%s ХОТ", town) : TextFormat("%s  •  %s аймгийн төв", town, Provinces()[(size_t)provinceIndex].name),
                      3.0f);
        }
        inTown = nowInTown;
    }

    // Камерын горим: V (утсан дээр "КАМЕР" товч) — 1-р / 3-р этгээд. Унаа, шат, цонхонд 3-р этгээд.
    if (InKeyPressed(KEY_V))
    {
        progress.firstPerson = !progress.firstPerson;
        recruitNotice = progress.firstPerson ? "КАМЕР: 1-Р ЭТГЭЭД" : "КАМЕР: 3-Р ЭТГЭЭД";
        recruitNoticeTimer = 1.4f;
        Save();
    }
    // (нөгөө тоглогчийн нисдэг тэргэнд буудагч: нүднээсээ доош газрыг харж онилно)
    camera.SetFirstPerson((progress.firstPerson && RideVehicle() < 0 && !player.IsTraversing()) || heliPassenger >= 0);
    camera.SetTraversing(player.IsTraversing());
    if (player.IsTraversing())
    {
        camera.Guide(player.TraverseFacing(), 0.03f, dt); // бараг хэвтээ: цонхны нүхээр харна
    }
    // Жолоодож байхад камер унааны төвийг, унааны өндөрт тааруулж харна (суудлыг тойрвол урт машины дотор орно)
    Vector3 cameraFocus = player.Position();
    float cameraDrop = player.CameraDrop();
    if (RideVehicle() >= 0 && heliPassenger < 0)
    {
        const Vehicle& vehicle = garage.At(RideVehicle());
        float height = 2.0f;
        switch (vehicle.type)
        {
        case VehicleType::Truck: height = 3.4f; break;
        case VehicleType::Jeep: height = 2.3f; break;
        case VehicleType::Suv: height = 2.2f; break;
        case VehicleType::Horse: height = 2.4f; break;
        case VehicleType::Helicopter: height = 4.6f; break;
        case VehicleType::Armored: height = 3.2f; break;
        default: height = 1.9f; break;
        }
        cameraFocus = vehicle.position;
        cameraDrop = config.cameraTargetHeight - height;
    }
    else if (heliPassenger >= 0)
    {
        // Хаалганы буудагч: нүд нь онгорхой хаалганы гадна ирмэг дээр (бүхээгийн дотор, нисгэгч харааг хаахгүй),
        // хаалганаас гадагш талын хагас бөмбөрцөгт л эргэнэ
        float doorFacing = 0.0f;
        const Vector3 seat = garage.HelicopterSeat(heliPassenger, HeliSeatOf(heliPassenger, OwnWho()), doorFacing);
        cameraFocus = { seat.x + std::sin(doorFacing) * 1.1f, seat.y, seat.z + std::cos(doorFacing) * 1.1f };
        cameraDrop = config.cameraTargetHeight - 0.7f;
        const float off = std::remainder(camera.Yaw() - doorFacing, 2.0f * PI);
        if (std::fabs(off) > 1.5f) camera.SetView(doorFacing + std::clamp(off, -1.5f, 1.5f), camera.Pitch());
    }
    if (gunnerVehicle >= 0 && garage.At(gunnerVehicle).type == VehicleType::Armored)
    {
        // Хуягт машины пулемётод: камер (онилгоо) пулемётын эргэх хязгаараас (урдаасаа ±kArmorTraverse) гарахгүй
        const float heading = garage.At(gunnerVehicle).heading;
        const float off = std::remainder(camera.Yaw() - heading, 2.0f * PI);
        if (std::fabs(off) > kArmorTraverse) camera.SetView(heading + std::clamp(off, -kArmorTraverse, kArmorTraverse), camera.Pitch());
    }
    camera.SetRiding(garage.IsDriving());
    camera.Update(dt, config, world, cameraFocus, aiming, cameraExtra, scoped, cameraDrop);
    if (aiming)
    {
        player.AimAtPoint(CrosshairTarget());
    }

    // Нөгөө тоглогчийн нисдэг тэргэнд суусан: хаалганы хүнд пулемёт (хязгааргүй сум) — газар луу буудна
    arsenal.SetMounted(heliPassenger >= 0 || (gunnerVehicle >= 0 && garage.At(gunnerVehicle).type == VehicleType::Armored));
    arsenal.Update(dt);
    player.SetReload(arsenal.ReloadProgress());
    // Дараалсан буудлагын тархалт: буудахаа больсны дараа хурдан, буудсаар байхад аажим буурна
    sprayHeat = std::max(0.0f, sprayHeat - dt * (GetTime() - sprayShotAt > 0.25 ? 10.0f : 2.0f));
    if (!enclosed)
    {
        UpdateShooting(); // бүхээгтэй машин дотроос буудаж болохгүй
    }

    {
        PROFILE_SCOPE("soldiers update");
        squad.Update(dt, world, player.Position(), horde, tracers, particles);
    }
    TrackSoldierLosses();
    UpdateWorldEvents(dt);
    UpdateDowned(dt);
    UpdateTutorial(dt);
    UpdateFeedback(dt);
    // Тулаан: AI дайчдын эсрэг баг руу оносон сум
    for (const HumanHit& hit : squad.TakeHumanHits())
    {
        TraceLog(LOG_INFO, "BATTLE: AI hit %d for %.0f", hit.id, hit.damage);
        const float damage = hit.damage * PvpScale(); // хүн хоорондын хохирол (Team.h); тулааны эхэнд 0
        if (hit.id == kHostTarget) player.TakeDamage(damage);
        else if (hit.id <= kGuestTarget) DamageGuest(kGuestTarget - hit.id, damage);
        else if (hit.id >= 0 && hit.id < squad.Total()) squad.Damage(hit.id, damage, "дайсны цэргийн сум");
    }
    grenades.Update(dt, world, horde, player, particles, garage);
    // Бензинтэй торх: гранат, пуужингийн дэлбэрэлт, хурдтай унаа дэлбэлнэ; тоглогч дундуур нь гарахгүй.
    for (const Grenades::BlastEvent& blast : grenades.TakeBlasts())
    {
        barrels.Blast(blast.position, blast.radius);
        // Унаа: төвөөс (их биеийн хэмжээг хасаад) зайнаас хамаарсан хохирол; эзэмшигч тал тооцно (HitVehicle)
        for (int i = 0; i < garage.Count(); ++i)
        {
            const Vehicle& vehicle = garage.At(i);
            if (vehicle.wrecked) continue;
            const Vector3 body = Vector3Add(vehicle.position, { 0.0f, IsHelicopter(vehicle.type) ? 2.5f : 1.0f, 0.0f });
            const float distance = std::max(0.0f, Vector3Distance(body, blast.position) - SpecFor(vehicle.type).radius * 0.6f);
            if (distance >= blast.radius) continue;
            HitVehicle(i, blast.damage * (1.0f - distance / blast.radius), blast.position,
                       Vector3Normalize(Vector3Subtract(body, blast.position)));
        }
        if (coopGuest) net.SendBlast(blast.position, blast.radius, blast.damage); // хост тооцно
    }
    if (garage.IsDriving())
    {
        const Vehicle& driven = garage.At(garage.Driven());
        barrels.Ram(driven.position, SpecFor(driven.type).radius, std::fabs(driven.speed));
    }
    for (const GuestPeer& peer : guests)
    {
        if (coopGuest || peer.vehicle < 0 || peer.vehicle >= garage.Count()) continue;
        const Vehicle& remote = garage.At(peer.vehicle); // зочны унаа (хост дэлбэлж, зочинд мэдэгдэнэ)
        barrels.Ram(remote.position, SpecFor(remote.type).radius, std::fabs(remote.speed));
    }
    barrels.Update(dt, horde, player, squad, particles);
    if (RideVehicle() < 0)
    {
        Vector3 position = player.Position();
        barrels.PushOut(position, config.playerRadius);
        player.Nudge(position.x, position.z);
    }
    particles.Update(dt, world);
    precipitation.Update(dt, camera.Get().position, environment.Weather(), environment.Wind(), environment.PrecipitationAmount(),
                         [this](float x, float z) { return world.GroundHeight(x, z); });
    if (!coopGuest)
    {
        PROFILE_SCOPE("zombies update");
        horde.Update(dt, world, player, squad); // зочин: зомбинууд хостоос (UpdateCoopMission)
    }
    ExploderBlasts();
    SendHostSnapshot(dt);
    if (options.screenshotPath && options.autoPlay)
    {
        player.Heal(1.0e6f); // автомат туршилтын дүр үхэхгүй: даалгаврын логикийг л шалгана
    }
    tracers.Update(dt);

    int kills = 0;
    horde.TakeRewards(progress.coins, kills);
    progress.kills += kills;
    missionKills += kills;

    // Зомбины хурд: тухайн аймгийн үед устгасан тоо (хадгалагдана) 1000 тутамд 1.5 дахин
    if (!coopGuest)
    {
        const int stageKills = mission.KilledSmall() + mission.KilledBig();
        if (stageKills < lastStageKills) TraceLog(LOG_INFO, "MISSION: kill count went down %d -> %d", lastStageKills, stageKills);
        lastStageKills = stageKills;
        const int level = stageKills / kKillsPerSpeedup;
        const float multiplier = std::min(kMaxZombieSpeedMultiplier, std::pow(kZombieSpeedupStep, (float)level));
        if (multiplier > horde.SpeedMultiplier() + 0.01f && state == GameState::Playing && missionFrame > 2)
        {
            recruitNotice = multiplier >= kMaxZombieSpeedMultiplier ? "ЗОМБИНУУД ХАМГИЙН ХУРДАН БОЛЛОО!" : "ЗОМБИНУУД ХУРДСАЛАА!";
            Audio::Announce(multiplier >= kMaxZombieSpeedMultiplier ? "fastest" : "faster");
            recruitNoticeTimer = 2.5f;
        }
        // Нэг тоглолтын дотор зөвхөн өснө (тоо түр буурвал хурд буурч дахин өсөх бүрд мэдэгдэл анивчдаг байв).
        // Шинэ тоглолтод StartMission 1 болгоно.
        if (multiplier > horde.SpeedMultiplier()) horde.SetSpeedMultiplier(multiplier);
    }

    // "+N" зоос: шинэ устгалтуудыг нэмж, хуучныг (1.4 сек) арилгана
    killRewardBuffer.clear();
    horde.TakeKillRewards(killRewardBuffer);
    for (const ZombieHorde::KillReward& reward : killRewardBuffer)
    {
        coinPopups.push_back({ reward.position, reward.coins, 0.0f });
        // 100 устгалт тутам сүүлчийн зомбины байрнаас эмнэлгийн хайрцаг унана
        if (++medKitKills % MedKits::kKillsPerKit == 0)
        {
            medKits.Drop(world, reward.position);
            recruitNotice = "ЭМНЭЛЭГ УНАЛАА! — газрын зураг дээрх улаан загалмай";
            Audio::Announce("medkit");
            recruitNoticeTimer = 3.0f;
        }
    }
    Vector3 pickedKit = {};
    if (medKits.Update(dt, player, squad, &pickedKit))
    {
        if (coopGuest) net.SendPickup(pickedKit);
        recruitNotice = "АМЬ 100% БОЛЛОО";
            Audio::Announce("full_health");
        recruitNoticeTimer = 2.0f;
    }
    for (CoinPopup& popup : coinPopups) popup.age += dt;
    coinPopups.erase(std::remove_if(coinPopups.begin(), coinPopups.end(), [](const CoinPopup& p) { return p.age > 1.4f; }),
                     coinPopups.end());

    if (coopGuest)
    {
        // Зочин: даалгавар, шагнал, ялалтыг хост тооцно (UpdateCoopMission, UpdateNetwork). Дэлгүүр өөрийн зоосоор.
        recruitNoticeTimer = std::max(0.0f, recruitNoticeTimer - dt);
        inShop = player.IsAlive() && !garage.IsDriving() && !player.IsTraversing() &&
                 world.InSafeRoom(player.Position().x, player.Position().z);
        if (inShop && InKeyPressed(KEY_E)) OpenShop();
        // Даалгаврын объект: бичгийг энд харуулж, E-г хост руу илгээнэ (хост шалгаж биелүүлнэ, ахиц StageSync-ээр ирнэ)
        guestInteractCooldown = std::max(0.0f, guestInteractCooldown - dt);
        int objective = -1, item = -1;
        const bool canAct = player.IsAlive() && !player.IsDowned() && !inShop && !battleActive && !player.IsTraversing();
        if (mission.GuestInteract(player.Position(), canAct && guestInteractCooldown <= 0.0f, RideVehicle() < 0, InKeyPressed(KEY_E), objective, item))
        {
            net.SendGuestInteract(objective, item);
            guestInteractCooldown = 1.0f;
        }
        return;
    }

    if (!player.IsAlive())
    {
        // Удирдаж байсан гишүүн үхсэн: амьд үлдсэн гишүүн рүү шилжинэ. Гурвуулаа үхвэл даалгавар бүтэлгүйтнэ.
        bool switched = false;
        for (int member = 0; member < kTeamSize && !switched; ++member)
        {
            switched = SwitchMember(member, true);
        }
        if (!switched && !skirmish) // (найзуудын тулаан: дуустал хүлээнэ)
        {
            Save();
            if (battleActive && takeoverBattle)
            {
                // Тасарсан хостын AI баг ялав (энэ тоглогч серверт зочин): хост ялсанд мэдэгдэнэ
                TraceLog(LOG_INFO, "BATTLE: absent host's AI team won");
                Account::ReportBattle(false, true);
                takeoverBattle = false;
                battleActive = false;
            }
            else if (battleActive)
            {
                LoseBattleAsHost(); // (state = Lost)
                OpenEndDialog("ТУЛААНД ЯЛАГДЛАА", "Таны 3 дайчин бүгд унав.", true);
                return;
            }
            if (AnyGuest())
            {
                // Хамтын тоглолт: зочинд мэдэгдэнэ (эс бөгөөс тэр юу болсныг мэдэлгүй газрын зураг руу шидэгддэг байв)
                net.SendMissionLost();
                OpenEndDialog("БАГ ЯЛАГДЛАА", "Хамтын тоглолт дууслаа: таны баг бүгд унав.", false);
            }
            state = GameState::Lost;
            return;
        }
    }

    // --- Даалгаврууд: E товчоор объекттой харилцана (унаанаас буусан үед) ---
    bool interact = InKeyPressed(KEY_E) && !player.IsDowned();
    if (options.screenshotPath && options.autoPlay)
    {
        interact = mission.AutoPlay(dt, world, player, horde) || interact; // туршилтын автомат тоглолт
        if (options.stopAfter > 0 && mission.CompletedCount() >= options.stopAfter)
        {
            interact = false; // заасан тооны даалгаврын дараа зогсоно (хадгалалтыг шалгахад)
        }
    }
    // --- Дэлгүүр: дотор нь орж E дарахад цэс нээгдэнэ (цэрэг, зэвсэг, гранат, амь зоосоор) ---
    recruitNoticeTimer = std::max(0.0f, recruitNoticeTimer - dt);
    inShop = !garage.IsDriving() && !player.IsTraversing() && world.InSafeRoom(player.Position().x, player.Position().z);
    if (inShop && interact)
    {
        interact = false; // даалгаврын объекттой давхар харилцахгүй
        OpenShop();
        return;
    }

    const bool autoStopped = options.autoPlay && options.stopAfter > 0 && mission.CompletedCount() >= options.stopAfter;
    if (!autoStopped)
    {
        std::vector<Vector3> partners;
        if (net.Connected() && !battleActive)
        {
            ForEachOtherPlayer([&](const RemoteFigure& partner, const std::string&, int) {
                if (partner.alive) partners.push_back(partner.position);
            });
        }
        mission.SetPartners(partners);
        mission.Update(dt, world, player, horde, squad, interact, RideVehicle() < 0);
    }

    mission.TakeReward(); // даалгаврын зоосны шагнал байхгүй (Gold зөвхөн серверийн дүрмээр)
    if (mission.TakeDirty())
    {
        Save(); // даалгаврын явц шууд хадгалагдана
    }

    // Бүх даалгавар биелж, үеийн нөөц (1500 жижиг, 300 том зомби) устгагдсан: аймаг чөлөөлөгдөнө.
    // Холбоогоор онгоц дуудаж үлдсэн зомбийг бөмбөгдөх богино кино явж, дуусахад ялалтын дэлгэц гарна.
    // (Автомат туршилт нөөцийг заагаагүй бол зөвхөн даалгаврын логикийг шалгана.)
    const bool quotaRequired = !(options.screenshotPath && options.autoPlay) || options.quotaSmall >= 0;
    // Тулааны үеэр үе дуусахгүй (дуусвал сервер өрөөг хааж тулаан хүчингүй болно: ялагдах гэж буй хост зугтана).
    // Тулаан шийдэгдмэгц аймаг чөлөөлөгдөнө.
    completeBlockedNotice = std::max(0.0f, completeBlockedNotice - dt);
    if (mission.IsComplete() && (mission.QuotaMet() || !quotaRequired) && battleActive)
    {
        if (completeBlockedNotice <= 0.0f) SetNotice("Даалгавар биеллээ — тулаан дуусмагц аймаг чөлөөлөгдөнө", 3.0f);
        completeBlockedNotice = 8.0f;
    }
    else if (mission.IsComplete() && (mission.QuotaMet() || !quotaRequired))
    {
        lastReward = 0; // аймаг чөлөөлөхөд зоос өгөхгүй
        progress.liberated[provinceIndex] = true;
        progress.stages[(size_t)provinceIndex] = StageSave{}; // дараагийн удаа шинээр эхэлнэ
        Save();
        journalOpen = false;
        shopOpen = false;
        fullMap.Close();
        airstrike.Start(player.Position(), camera.Yaw());
        if (net.Connected() && AnyGuest()) net.SendAirstrike(player.Position(), camera.Yaw()); // зочин ч үзнэ
        state = GameState::Airstrike;
    }
}

void Game::UpdateAirstrike(float dt)
{
    if (coopGuest)
    {
        // Зочин: зомбинуудын үхлийг хостын snapshot-оос авна; кино дуусахад хост MissionWon илгээнэ.
        player.Heal(1.0e6f);
        airstrike.Update(dt, world, horde, particles);
        UpdateCoopMission(dt);
        particles.Update(dt, world);
        tracers.Update(dt);
        return;
    }
    UpdateCoopMission(dt); // хост: зочны дүрийг хөдөлгөсөөр

    // Кино: багийнхан үхэхгүй (амийг дүүргэнэ), зомби, цэргүүд хөдөлсөөр (үхэх хөдөлгөөн харагдана).
    player.Heal(1.0e6f);
    for (Soldier& soldier : squad.All())
    {
        if (soldier.alive) soldier.health = soldier.maxHealth;
    }
    airstrike.Update(dt, world, horde, particles);
    horde.Update(dt, world, player, squad);
    squad.Update(dt, world, player.Position(), horde, tracers, particles);
    particles.Update(dt, world);
    tracers.Update(dt);
    int kills = 0;
    horde.TakeRewards(progress.coins, kills);
    progress.kills += kills;
    missionKills += kills;
    killRewardBuffer.clear();
    horde.TakeKillRewards(killRewardBuffer); // кинонд зоосны бичиг харуулахгүй
    SendHostSnapshot(dt);

    if (airstrike.Finished() || InKeyPressed(KEY_ENTER) || (InTouchMode() && InMousePressed(MOUSE_BUTTON_LEFT)))
    {
        if (!airstrike.Finished()) airstrike.Skip();
        airstrike.Update(0.0f, world, horde, particles); // үлдсэн зомбийг устгана
        airstrike.Stop();
        Save();
        if (Account::CurrentRoomRole() == Account::RoomRole::Host) Account::CompleteRoom(); // шагнал, өрөө хаагдана
        TraceLog(LOG_INFO, "STEP: stage_complete province %d", provinceIndex + 1);
        if (net.Connected() && AnyGuest())
        {
            myStats.kills = missionKills;
            SendMyStats();
            net.SendMissionWon(params.reward);
        }
        if (AnyGuest() && joinCoop && Account::Enabled()) SetNotice(TextFormat("ХАМТ ДАВЛАА! Хүн бүр +%d Gold", Account::CoopReward()), 5.0f);
        state = GameState::Won;
    }
}

// ---------------------------------------------------------------- Тоглоомын цэс (ESC)
namespace
{
    enum class PauseItem { Resume, Graphics, Sound, Language, Fullscreen, FrameRate, Map, Quit };

    // Компьютерийн FPS хязгаар (Progress::frameLimit): 0 = дэлгэцийн давтамж (VSync), хязгааргүй = 0 FPS
    const int kFrameLimits[5] = { -1, 60, 120, 144, 0 };


    // Одоогийн төлөвт харагдах мөрүүд (газрын зураг дээр "Газрын зураг руу буцах" байхгүй; утсан дээр бүтэн дэлгэц байхгүй).
    int PauseItems(bool playing, PauseItem* out)
    {
        int count = 0;
        out[count++] = PauseItem::Resume;
        out[count++] = PauseItem::Graphics;
        out[count++] = PauseItem::Sound;
        if (LanguageSelectable()) out[count++] = PauseItem::Language; // (Монголоос гадна)
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__) && !defined(ZM_IOS)
        if (!InTouchMode()) out[count++] = PauseItem::Fullscreen;
        if (!InTouchMode()) out[count++] = PauseItem::FrameRate;
#endif
        if (playing) out[count++] = PauseItem::Map;
#if !defined(__EMSCRIPTEN__) // хөтөч дээр "гарах" хэрэггүй: tab-аа хаана
        out[count++] = PauseItem::Quit;
#endif
        return count;
    }

    Rectangle PauseRow(int index, int count)
    {
        const float width = 420.0f, height = 60.0f, gap = 12.0f;
        const float total = (float)count * height + (float)(count - 1) * gap;
        const float top = ((float)ViewHeight() - total) * 0.5f + 30.0f;
        return { ((float)ViewWidth() - width) * 0.5f, top + (float)index * (height + gap), width, height };
    }
}

void Game::OpenPause()
{
    paused = true;
    EnableCursor();
}

void Game::ClosePause()
{
    paused = false;
    if (state == GameState::Playing && !journalOpen && !shopOpen && !fullMap.IsOpen()) LockCursor();
}

void Game::SetFullscreen(bool enabled)
{
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__) && !defined(ZM_IOS)
    // Хүрээгүй бүтэн цонх (alt-tab хурдан). UI 1280x720-д зориулсан тул бүтэн дэлгэцэд 720 өндөртэй
    // дотоод зургаар зурж, дэлгэцэнд сунгана (газрын зураг, HUD-ийн байрлал ижил хэвээр).
    if (enabled != IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE)) ToggleBorderlessWindowed();
    ViewShutdown();
    // Өргөн нь 1280-аас багагүй (16:10, 4:3 дэлгэцэд газрын зургийн баруун самбар тасрахгүй).
    const int fitHeight = (int)std::ceil(1280.0 * GetScreenHeight() / std::max(1, GetScreenWidth()));
    ViewInit(enabled ? std::max(720, fitHeight) : options.viewHeight);
#endif
    progress.fullscreen = enabled;
    Save();
}

void Game::UpdatePauseMenu()
{
    PauseItem items[8];
    const int count = PauseItems(state == GameState::Playing, items);
    int chosen = -1;
    for (int i = 0; i < count; ++i)
    {
        if (InKeyPressed(KEY_ONE + i) || (InMousePressed(MOUSE_BUTTON_LEFT) && CheckCollisionPointRec(InPointer(), PauseRow(i, count))))
        {
            chosen = i;
        }
    }
    if (chosen < 0) return;

    switch (items[chosen])
    {
    case PauseItem::Resume: ClosePause(); break;
    case PauseItem::Graphics:
        progress.graphicsAuto = false; // тоглогчийн сонголт: автоматаар солихгүй
        progress.graphics = (progress.graphics + 2) % 3; // өндөр -> дунд -> бага -> өндөр
        environment.SetQuality(progress.graphics);
        Save();
        break;
    case PauseItem::Sound:
        // 100% -> 60% -> 30% -> үгүй -> 100%
        if (!progress.sound) { progress.sound = true; progress.soundLevel = 0; }
        else if (progress.soundLevel >= 2) progress.sound = false;
        else ++progress.soundLevel;
        Audio::SetVolume(progress.sound ? kSoundLevels[progress.soundLevel] : 0.0f);
        Save();
        break;
    case PauseItem::Language:
        SetLanguage(English() ? Language::Mongolian : Language::English);
        progress.language = LanguageSaveValue();
        Save();
        break;
    case PauseItem::Fullscreen: SetFullscreen(!progress.fullscreen); break;
    case PauseItem::FrameRate:
        progress.frameLimit = (progress.frameLimit + 1) % 5;
        ApplyFrameLimit();
        Save();
        break;
    case PauseItem::Map:
        paused = false;
        ReturnToMap();
        break;
    case PauseItem::Quit:
        Save();
        quitRequested = true;
        break;
    }
}

void Game::UpdateVehicleBlockers()
{
    // Явган хүн, зомби унааны дундуур гарахгүй: унаа бүр урт тэнхлэгийнхээ дагуух капсул. Хурдан явж буй унаа
    // (мөргөж дайрах тооцоотой) ба тоглогчийн жолоодож буй нь орохгүй.
    std::vector<VehicleBlocker> blockers;
    blockers.reserve((size_t)garage.Count());
    for (int i = 0; i < garage.Count(); ++i)
    {
        const Vehicle& v = garage.At(i);
        if (std::fabs(v.speed) > 3.0f || (garage.IsDriving() && i == garage.Driven())) continue;
        // Капсул загварын бодит хэмжээгээр: өргөн = хагас өргөн, урд хойд үзүүр бампер хүртэл (өмнө нь радиусаар
        // тооцож урд, хойд үзүүр 0.7 м богино байж хүн, зомби, камер машины капот руу нэвтэрдэг байв)
        const Vector2 half = VehicleHalfSize(v.type);
        const float reach = std::max(0.0f, half.y - half.x);
        const Vector2 along = { std::sin(v.heading) * reach, std::cos(v.heading) * reach };
        const Vector2 center = { v.position.x, v.position.z };
        blockers.push_back({ Vector2Subtract(center, along), Vector2Add(center, along), half.x, v.position.y - 0.3f,
                             v.position.y + 1.7f });
    }
    world.SetVehicleBlockers(std::move(blockers));
}

void Game::ApplyFrameLimit()
{
#if !defined(__ANDROID__) && !defined(__EMSCRIPTEN__) && !defined(ZM_IOS)
    // Дэлгэцийн давтамжаар: VSync (тасархай зураггүй, 144 Hz дэлгэц дээр 144). Бусад: VSync унтраад тогтсон
    // хязгаар (120, 144) эсвэл хязгааргүй (хүчтэй компьютерт хамгийн бага хоцрогдол).
    const int index = std::clamp(progress.frameLimit, 0, 4);
    if (index == 0)
    {
        SetWindowState(FLAG_VSYNC_HINT);
        const int refresh = GetMonitorRefreshRate(GetCurrentMonitor());
        SetTargetFPS(refresh > 0 ? refresh : config.targetFps);
    }
    else
    {
        ClearWindowState(FLAG_VSYNC_HINT);
        SetTargetFPS(kFrameLimits[index]);
    }
    TraceLog(LOG_INFO, "GAME: frame limit %d (vsync %s)", index == 0 ? GetMonitorRefreshRate(GetCurrentMonitor()) : kFrameLimits[index],
             index == 0 ? "on" : "off");
#endif
}

void Game::DrawPauseMenu() const
{
    Ui::Backdrop(0.7f);

    PauseItem items[8];
    const int count = PauseItems(state == GameState::Playing, items);
    const Rectangle first = PauseRow(0, count), last = PauseRow(count - 1, count);
    const Rectangle panel = { first.x - 30.0f, first.y - 90.0f, first.width + 60.0f, last.y + last.height - first.y + 150.0f };
    Ui::Panel(panel, { Ui::kPanelSolid.r, Ui::kPanelSolid.g, Ui::kPanelSolid.b, 244 });
    Ui::CornerBrackets(panel, Ui::kAccent, 16.0f, 2.0f);
    Ui::DrawIcon(Ui::Icon::Pause, { first.x, panel.y + 28.0f, 28.0f, 28.0f });
    Ui::Header(first.x + 38.0f, panel.y + 26.0f, first.width - 38.0f, "ЦЭС",
               state == GameState::Playing ? "Тоглолт түр зогссон" : nullptr, 28);

    const Vector2 pointer = InPointer();
    for (int i = 0; i < count; ++i)
    {
        const Rectangle row = PauseRow(i, count);
        const char* label = "";
        switch (items[i])
        {
        case PauseItem::Resume: label = "Үргэлжлүүлэх"; break;
        case PauseItem::Sound:
            label = !progress.sound ? "Дуу: ҮГҮЙ" : progress.soundLevel == 0 ? "Дуу: 100%" : progress.soundLevel == 1 ? "Дуу: 60%" : "Дуу: 30%";
            break;
        case PauseItem::Graphics:
            label = progress.graphics == 2 ? "График: ӨНДӨР" : progress.graphics == 1 ? "График: ДУНД" : "График: БАГА";
            break;
        case PauseItem::Language: label = English() ? "Language: ENGLISH" : "Хэл: МОНГОЛ"; break;
        case PauseItem::Fullscreen: label = progress.fullscreen ? "Бүтэн дэлгэц: ТИЙМ" : "Бүтэн дэлгэц: ҮГҮЙ"; break;
        case PauseItem::FrameRate:
            label = progress.frameLimit == 0 ? TextFormat("FPS: ДЭЛГЭЦЭЭР (%d)", GetMonitorRefreshRate(GetCurrentMonitor()))
                  : progress.frameLimit == 4 ? "FPS: ХЯЗГААРГҮЙ"
                                             : TextFormat("FPS: %d", kFrameLimits[progress.frameLimit]);
            break;
        case PauseItem::Map: label = "Газрын зураг руу буцах"; break;
        case PauseItem::Quit: label = "Тоглоомоос гарах"; break;
        }
        const bool hover = !InTouchMode() && CheckCollisionPointRec(pointer, row);
        const bool danger = items[i] == PauseItem::Quit;
        Ui::MenuRow(row, hover, danger);
        if (!InTouchMode()) Ui::KeyBadge(TextFormat("%d", i + 1), (int)row.x + 16, (int)row.y + 17, 16, Ui::kTextDim);
        // Мөрийн баруун талд үйлдлийн икон
        Ui::Icon icon = Ui::Icon::Play;
        switch (items[i])
        {
        case PauseItem::Resume: icon = Ui::Icon::Play; break;
        case PauseItem::Graphics: icon = Ui::Icon::Settings; break;
        case PauseItem::Sound: icon = Ui::Icon::Sound; break;
        case PauseItem::Language: icon = Ui::Icon::Settings; break;
        case PauseItem::Fullscreen: icon = Ui::Icon::Fullscreen; break;
        case PauseItem::FrameRate: icon = Ui::Icon::Settings; break;
        case PauseItem::Map: icon = Ui::Icon::Back; break;
        case PauseItem::Quit: icon = Ui::Icon::Close; break;
        }
        Ui::DrawIcon(icon, { row.x + row.width - 44.0f, row.y + (row.height - 24.0f) * 0.5f, 24.0f, 24.0f },
                     hover ? WHITE : Fade(WHITE, 0.75f));
        Ui::TextDisplay(label, (int)row.x + 64, (int)(row.y + (row.height - 22.0f) * 0.5f), 22,
                        danger ? Ui::kDanger : hover ? Ui::kAccent : Ui::kText);
    }
    const char* help = InTouchMode() ? "Мөрийг товшино уу" : "ESC — үргэлжлүүлэх    F11 — бүтэн дэлгэц";
    Ui::Text(help, (int)(panel.x + (panel.width - (float)Ui::Measure(help, 15)) * 0.5f), (int)(last.y + last.height) + 22, 15,
             Ui::kTextDim);
}


void Game::CloseJournal()
{
    journalOpen = false;
    if (state == GameState::Playing)
    {
        LockCursor();
    }
}

// ---------------------------------------------------------------- Зураглал

void Game::RenderShadows() const
{
    const bool cinematic = state == GameState::Airstrike;
    const Camera3D view = cinematic ? airstrike.GetCamera() : camera.Get();
    // Сүүдрийн хүрээний төв: камерын урд талд (харагдах хэсэг их хэмжээгээр багтана)
    Vector3 forward = Vector3Subtract(view.target, view.position);
    forward.y = 0.0f;
    forward = Vector3Length(forward) > 0.001f ? Vector3Normalize(forward) : Vector3{ 0.0f, 0.0f, 1.0f };
    const float radius = environment.ShadowRadius();
    Vector3 center = Vector3Add(view.position, Vector3Scale(forward, radius * 0.45f));
    center.y = world.GroundHeight(center.x, center.z);

    // Холын сүүдэр ("өндөр" график): ойрын хүрээнээс цааш барилга, мод, газар (хөдөлдөг зүйлсгүй)
    const float farRadius = environment.FarShadowRadius();
    Vector3 farCenter = Vector3Add(view.position, Vector3Scale(forward, farRadius * 0.55f));
    farCenter.y = world.GroundHeight(farCenter.x, farCenter.z);
    if (environment.BeginFarShadowPass(farCenter))
    {
        world.DrawShadowCasters(farCenter, farRadius * 1.1f, environment.DepthMaterial());
        environment.EndShadowPass();
    }

    if (!environment.BeginShadowPass(center)) return;

    world.DrawShadowCasters(center, radius * 1.1f, environment.DepthMaterial());
    if (environment.Quality() < 2)
    {
        environment.EndShadowPass(); // "дунд" график: зөвхөн барилга, мод, газрын сүүдэр (хүмүүс, унаа үгүй)
        return;
    }

    garage.Draw(center, radius * 1.4f, &environment.DepthMaterial(), true);
    SetPropDepthMaterial(&environment.DepthMaterial()); // хүмүүсийн барьсан бууны загвар
    Profile::SetShadowPass(true);
    SetCharacterShadowMaterial(&environment.CharacterDepthMaterial());
    {
        PROFILE_SCOPE("shadow: characters");
        squad.Draw(center, false);
        SetBearMaterial(&environment.DepthMaterial(), true);
        horde.Draw(view.position, 12.0f, false); // зомби олон тул зөвхөн хамгийн ойрынх нь сүүдэр тусгана
        SetBearMaterial(nullptr);
        if (player.IsAlive()) player.Draw(config, false); // 1-р этгээдийн үед ч өөрийн сүүдэр харагдана
    }
    Profile::SetShadowPass(false);
    barrels.Draw(center);
    // (Хост: зочид; зочин: бусад зочид, доор хост ба цэргүүд)
    ForEachOtherPlayer([&](const RemoteFigure& figure, const std::string&, int who) {
        if (who > 0 && (!coopGuest || guestPlaced)) DrawRemoteFigure(figure, TeamMemberLook(figure.member, figure.skin));
    });
    if (coopGuest && guestPlaced)
    {
        DrawRemoteFigure(hostFigure, TeamMemberLook(hostFigure.member, hostFigure.skin));
        for (const RemoteFigure& soldier : hostSoldiers) DrawRemoteFigure(soldier, TeamMemberLook(soldier.member, soldier.skin));
    }
    SetCharacterShadowMaterial(nullptr);
    SetPropDepthMaterial(nullptr);
    environment.EndShadowPass();
}

void Game::DrawMissionScene() const
{
    const bool cinematic = state == GameState::Airstrike;
    const Camera3D strikeView = airstrike.GetCamera();
    const Camera3D& view = cinematic ? strikeView : camera.Get();
    const Material& material = environment.GetMaterial();

    environment.DrawSky(view); // 2D: дэвсгэр (тэнгэр өөрөө доор, газар, барилгын дараа)

    BeginMode3D(view);
    ViewCull::Begin(view); // камерын ард байгаа дүрс, унааг зурахгүй

    // Гэрэлтүүлэг + манантай хэсэг. Ойрын зүйлс эхэлж: холын газар, тэнгэрийн далдлагдсан пикселийг
    // видео карт гүнээр нь шууд хаяна (shader ажиллахгүй)
    environment.Begin(view);
    // Ойрын өтгөн өвс: тоглогч дундуур нь явахад хажуу тийш нална
    world.SetGrass(environment.GrassMaterial(), environment.GrassRadius(), environment.GrassDensity());
    world.SetTreeMaterial(environment.TreeMaterial());
    environment.SetGrassPusher(player.Position());
    {
        PROFILE_SCOPE("draw world");
        world.Draw(view, material, environment.TerrainMaterial(), environment.DetailMaterial(), config.detailDistance,
                   environment.ShadowsEnabled());
        world.DrawDoors(view.position);
    }
    {
        PROFILE_SCOPE("draw vehicles");
        garage.Draw(view.position, config.vehicleDrawDistance, &environment.PropMaterial());
    }
    mission.Draw(view.position);
    {
        PROFILE_SCOPE("draw soldiers");
        squad.Draw(view.position, showDebug);
    }
    {
        PROFILE_SCOPE("draw zombies");
        SetBearMaterial(&environment.PropMaterial());
        horde.Draw(view.position, config.characterDrawDistance, showDebug);
    }
    if (cinematic || (!camera.IsScoped() && !camera.IsFirstPerson()))
    {
        player.Draw(config, showDebug); // дуран хараа, 1-р этгээдийн үед өөрийн бие харагдахгүй
        if (options.screenshotPath && std::getenv("ZM_HITBOX"))
        {
            // Туршилт: тоглогчийн онох хүрээг дүрстэй нь харьцуулна
            const BodyPosture posture = player.IsDowned() ? BodyPosture::Downed
                                      : player.GetStance() == Stance::Prone  ? BodyPosture::Prone
                                      : player.GetStance() == Stance::Crouch ? BodyPosture::Crouch : BodyPosture::Stand;
            DrawBodyHitbox(player.Position(), player.Facing(), posture);
        }
    }
    airstrike.Draw();
    barrels.Draw(view.position);
    medKits.Draw(view.position);
    events.Draw(view.position);
    // (Хост: зочид; зочин: бусад зочид, доор хост ба цэргүүд)
    ForEachOtherPlayer([&](const RemoteFigure& figure, const std::string&, int who) {
        if (who > 0 && (!coopGuest || guestPlaced)) DrawRemoteFigure(figure, TeamMemberLook(figure.member, figure.skin));
    });
    if (coopGuest && guestPlaced)
    {
        DrawRemoteFigure(hostFigure, TeamMemberLook(hostFigure.member, hostFigure.skin));
        for (const RemoteFigure& soldier : hostSoldiers) DrawRemoteFigure(soldier, TeamMemberLook(soldier.member, soldier.skin));
    }
    if (world.HasFarLand()) environment.DrawFarLand(world.FarLand(), view); // жинхэнэ уулс, гол (10 км)
    else environment.DrawMountains(view.position);
    environment.DrawSkyDome(view); // тэнгэр, од, сар: хагас тунгалаг зүйлсээс өмнө
    particles.Draw();
    grenades.Draw();
    rlDrawRenderBatchActive(); // дүрүүдийг хагас тунгалаг хашаанаас өмнө зурж дуусгана
    world.DrawTransparent(view, material);
    environment.End();
    movingHoles.clear();
    garage.CollectHoles(view.position, 90.0f, movingHoles);
    bulletHoles.Draw(view, environment.ParticleLight(), movingHoles); // хана, машин дээрх сумны ором
    particles.DrawSoft(view, environment.ParticleLight()); // цус, тоос, утаа, газрын толбо

    // Бороо, цас, шороо (гэрэлтүүлэггүй, шөнө бүдэг). Барилга дотор байхад зурахгүй.
    if (world.InteriorAt(view.position.x, view.position.z) < 0)
    {
        precipitation.Draw(view, 1.0f - environment.Night() * 0.75f);
    }

    // Гэрэлтүүлэггүй: сумны мөр, амны гал
    tracers.Draw();
    particles.DrawUnlit(view);
    medKits.DrawUnlit(view.position);
    events.DrawUnlit(view.position);
    if (state == GameState::Playing)
    {
        mission.DrawBeacons(world, view.position);
        if (!camera.IsScoped() && !fullMap.IsOpen()) navigator.Draw3D(view, player.Position()); // дээд талын 3D сум
    }
    if (showDebug)
    {
        world.DrawColliders(view.position);
    }
    if (!cinematic && camera.IsFirstPerson() && player.IsAlive() && !player.IsSwimming())
    {
        // 1-р этгээдийн зэвсэг, гар: хамгийн сүүлд, гүнийг цэвэрлээд өөрийн проекцоор (ойрын хавтгай 1 см) зурна.
        // Ингэснээр гар камерт ойр (том, CS маягийн) байж болно, хана руу тулахад зэвсэг ханан дотор орохгүй.
        // (Өмнө нь ертөнцийн проекцоор (ойрын хавтгай 25 см) зурдаг тул гар хол, жижиг, ханаар нэвтэрдэг байв.)
        environment.ClearDepth();
        rlMatrixMode(RL_PROJECTION);
        rlPushMatrix();
        rlLoadIdentity();
        const double aspect = (double)rlGetFramebufferWidth() / (double)std::max(1, rlGetFramebufferHeight());
        rlMultMatrixf(MatrixToFloat(MatrixPerspective(view.fovy * DEG2RAD, aspect, 0.01, 60.0)));
        rlMatrixMode(RL_MODELVIEW);
        environment.Begin(view);
        // Зэвсэг солих: доороос өргөгдөнө (дэлгэцийн доош чиглэлд шилжүүлнэ)
        const float lower = 0.22f * (1.0f - weaponRaise) * (1.0f - weaponRaise);
        const Vector3 forward = Vector3Normalize(Vector3Subtract(view.target, view.position));
        const Vector3 down = Vector3Negate(Vector3Normalize(Vector3CrossProduct(Vector3CrossProduct(forward, view.up), forward)));
        rlPushMatrix();
        rlTranslatef(down.x * lower, down.y * lower, down.z * lower);
        SetViewModelArms(TeamMemberLook(activeMember, progress.leaderSkin).model);
        DrawViewModel(view, player.Held(), player.Recoil(), player.WalkPhase(), player.HorizontalSpeed() / config.walkSpeed,
                      player.ReloadProgress(), player.ActionProgress(), camera.AimBlend());
        rlPopMatrix();
        environment.End();
        rlDrawRenderBatchActive();
        rlMatrixMode(RL_PROJECTION);
        rlPopMatrix();
        rlMatrixMode(RL_MODELVIEW);
    }
    ViewCull::End();
    EndMode3D();
}

void Game::CollectMapMarkers(std::vector<MapMarker>& out) const
{
    mission.MapMarkers(out);
    std::vector<Vector3> happenings;
    events.Markers(happenings);
    for (const Vector3& at : happenings) out.push_back({ at, MarkerKind::Event, -1, "Гэнэтийн үйл явдал", false });
    {
        // Унасан хамтрагч: хаана байгааг үргэлж (ойроос ч) заана
        if (net.Connected() && !battleActive)
        {
            ForEachOtherPlayer([&](const RemoteFigure& other, const std::string&, int) {
                if (other.alive && (other.flags & Net::kDowned))
                    out.push_back({ other.position, MarkerKind::Rescue, kMarkerAlways, "Нөхрөө босго! (дэргэд нь зогс)", true });
            });
        }
    }
    if (shrinkZone.active && HorizontalDistance(player.Position(), { shrinkZone.center.x, 0.0f, shrinkZone.center.y }) > shrinkZone.Radius() * 0.75f)
    {
        const Vector3 at = { shrinkZone.center.x, world.GroundHeight(shrinkZone.center.x, shrinkZone.center.y), shrinkZone.center.y };
        out.push_back({ at, MarkerKind::Defend, kMarkerAlways, "Аюулгүй бүсийн төв", false });
    }
    for (const PingMark& ping : pings) out.push_back({ ping.position, MarkerKind::Ping, -1, PingText(ping.kind, ping.mine), false });
}

void Game::DrawObjectiveGuides() const
{
    if (state != GameState::Playing || camera.IsScoped() || fullMap.IsOpen()) return;
    const Camera3D& view = camera.Get();
    const Vector3 forward = Vector3Normalize(Vector3Subtract(view.target, view.position));
    const Vector3 me = player.Position();
    const float width = (float)ViewWidth(), height = (float)ViewHeight();
    const Vector2 center = { width * 0.5f, height * 0.5f };
    const Vector2 target = navigator.Active() ? navigator.Target() : Vector2{ 1e9f, 1e9f };

    // 1. Ойрын даалгаврын объектууд (45 м дотор): тэдгээрийн дээр жижиг төрлийн тэмдэг
    for (int i = 0; i < mission.ObjectiveCount(); ++i)
    {
        const ObjectiveState& objective = mission.State(i);
        if (objective.status != ObjectiveStatus::Active) continue;
        const ObjectiveDef& def = mission.Stage().objectives[(size_t)i];
        const float lift = def.type == ObjectiveType::CollectItems ? 1.2f : 2.3f;
        for (const MissionEntity& entity : objective.entities)
        {
            if (entity.used) continue;
            const float d = HorizontalDistance(me, entity.position);
            if (d > 45.0f) continue;
            const Vector3 at = { entity.position.x, entity.position.y + lift + 0.1f * std::sin((float)GetTime() * 3.0f + entity.position.x), entity.position.z };
            if (Vector3DotProduct(Vector3Subtract(at, view.position), forward) <= 0.5f) continue;
            const Vector2 p = ViewWorldToScreen(at, view);
            if (p.x < 0.0f || p.y < 0.0f || p.x > width || p.y > height) continue;
            const float radius = std::clamp(15.0f - d * 0.15f, 8.0f, 15.0f);
            DrawMarkerBadge(KindOf(def.type), p, radius, d < 4.0f ? 1.0f : 0.9f);
            if (d < 8.0f && def.action && def.action[0])
            {
                // Ойртоход: юу хийхийг тэмдгийн доор ("E — Цэргийг аврах")
                const char* text = InTouchMode() ? def.action : TextFormat("E \xE2\x80\x94 %s", def.action);
                const int w = Ui::MeasureBold(text, 15);
                const Rectangle pill = { p.x - (float)w * 0.5f - 8.0f, p.y + radius + 4.0f, (float)w + 16.0f, 22.0f };
                Ui::Fill(pill, Fade({ 20, 30, 43, 255 }, 0.85f));
                Ui::TextBold(text, (int)pill.x + 8, (int)pill.y + 3, 15, MarkerColor(KindOf(def.type)));
            }
        }
    }

    // 1б. Бүс цэвэрлэх, аварга: сүүлчийн цөөн зомби (8-аас бага) хаана байгааг улаан тэмдгээр (хананы цаанаас ч)
    {
        const int focus = mission.FocusObjective();
        if (focus >= 0)
        {
            const ObjectiveDef& def = mission.Stage().objectives[(size_t)focus];
            const ObjectiveState& objective = mission.State(focus);
            const bool boss = def.type == ObjectiveType::DefeatBoss;
            const int left = def.type == ObjectiveType::ClearZone ? mission.ZoneRemaining(focus) : boss ? 1 : -1;
            if (left > 0 && (boss || (objective.reserve == 0 && left <= 8)))
            {
                for (int z = 0; z < horde.Count(); ++z)
                {
                    const Zombie& zombie = horde.At(z);
                    if (!zombie.IsAlive() || zombie.zone != focus + 1 || (boss && !zombie.boss)) continue;
                    if (HorizontalDistance(zombie.mover.position, objective.location) > objective.radius + 40.0f && !boss) continue;
                    const Vector3 head = { zombie.mover.position.x, zombie.mover.position.y + (boss ? 5.0f : 2.4f), zombie.mover.position.z };
                    if (Vector3DotProduct(Vector3Subtract(head, view.position), forward) <= 0.5f) continue;
                    const Vector2 p = ViewWorldToScreen(head, view);
                    if (p.x < 0.0f || p.y < 0.0f || p.x > width || p.y > height) continue;
                    DrawMarkerBadge(boss ? MarkerKind::Boss : MarkerKind::Clear, p, boss ? 14.0f : 9.0f, 0.95f);
                }
            }
        }
    }

    // 1в. Тагнуул (мэргэн буудагчийн чадвар): ойрын зомбинууд хананы цаанаас ч
    if (scanTimer > 0.0f)
    {
        const float alpha = std::min(1.0f, scanTimer);
        for (int z = 0; z < horde.Count(); ++z)
        {
            const Zombie& zombie = horde.At(z);
            if (!zombie.IsAlive() || HorizontalDistance(zombie.mover.position, scanCenter) > kScanRadius) continue;
            const Vector3 head = { zombie.mover.position.x, zombie.mover.position.y + (zombie.boss ? 5.0f : 2.1f), zombie.mover.position.z };
            if (Vector3DotProduct(Vector3Subtract(head, view.position), forward) <= 0.5f) continue;
            const Vector2 p = ViewWorldToScreen(head, view);
            if (p.x < 0.0f || p.y < 0.0f || p.x > width || p.y > height) continue;
            DrawCircleV(p, 5.0f, Fade({ 255, 70, 60, 255 }, 0.85f * alpha));
            DrawRing(p, 6.0f, 8.0f, 0.0f, 360.0f, 16, Fade(BLACK, 0.5f * alpha));
        }
    }

    // 2. Даалгаврын байршил: харагдаж байвал тэр цэг дээр, үгүй бол дэлгэцийн ирмэг дээр сумтай.
    //    Бүсэд (30 м) орж ирэхэд алга болж, дээрх объектуудын тэмдэг заана.
    std::vector<MapMarker> markers;
    CollectMapMarkers(markers);
    const float margin = 64.0f;
    for (const MapMarker& marker : markers)
    {
        const float distance = HorizontalDistance(me, marker.position);
        const bool ping = marker.kind == MarkerKind::Ping || marker.objective == kMarkerAlways;
        if (!ping && (distance < 30.0f || (marker.objective < 0 && distance > 400.0f))) continue;
        const bool chosen = Vector2Distance(target, { marker.position.x, marker.position.z }) < 3.0f;
        const Vector3 at = { marker.position.x, marker.position.y + (ping ? 1.6f : 4.0f), marker.position.z };
        const bool behind = Vector3DotProduct(Vector3Subtract(at, view.position), forward) <= 0.0f;
        Vector2 p = ViewWorldToScreen(at, view);
        const bool inside = !behind && p.x > margin && p.y > margin && p.x < width - margin && p.y < height - margin;
        const float radius = marker.focus || chosen || ping ? 17.0f : 12.0f;
        const float alpha = marker.focus || chosen ? 1.0f : 0.8f;
        if (!inside)
        {
            // Ирмэг дээр: дэлгэцийн төвөөс тэмдгийн зүг (ард байвал эсрэг тийш) рүү, сумтай
            Vector2 dir = Vector2Subtract(p, center);
            if (behind) dir = Vector2Negate(dir);
            if (Vector2Length(dir) < 1.0f) dir = { 0.0f, 1.0f };
            dir = Vector2Normalize(dir);
            const float sx = (width * 0.5f - margin) / std::max(0.001f, std::fabs(dir.x));
            const float sy = (height * 0.5f - margin) / std::max(0.001f, std::fabs(dir.y));
            p = Vector2Add(center, Vector2Scale(dir, std::min(sx, sy)));
            const Vector2 side = { -dir.y, dir.x };
            const Vector2 tip = Vector2Add(p, Vector2Scale(dir, radius + 14.0f));
            const Vector2 b = Vector2Add(Vector2Add(p, Vector2Scale(dir, radius + 3.0f)), Vector2Scale(side, 8.0f));
            const Vector2 c = Vector2Add(Vector2Add(p, Vector2Scale(dir, radius + 3.0f)), Vector2Scale(side, -8.0f));
            const float cross = (b.x - tip.x) * (c.y - tip.y) - (b.y - tip.y) * (c.x - tip.x);
            const Color arrow = Fade(MarkerColor(marker.kind), alpha);
            if (cross < 0.0f) DrawTriangle(tip, b, c, arrow);
            else DrawTriangle(tip, c, b, arrow);
        }
        if (chosen || ping)
        {
            const float pulse = std::fmod((float)GetTime() * 0.9f, 1.0f);
            DrawRing(p, radius * (1.05f + 0.6f * pulse), radius * (1.2f + 0.6f * pulse), 0.0f, 360.0f, 32, Fade(WHITE, 0.8f * (1.0f - pulse)));
        }
        DrawMarkerBadge(marker.kind, p, radius, alpha, marker.objective >= 0 ? marker.objective + 1 : 0);
        // Зай (доор нь); одоо хийх / чиглэл заасан даалгаврын нэр (дээр нь)
        const char* meters = distance < 1000.0f ? TextFormat("%d м", (int)distance) : TextFormat("%.1f км", distance / 1000.0f);
        const int mw = Ui::MeasureBold(meters, 15);
        Ui::TextBold(meters, (int)(p.x - (float)mw * 0.5f) + 1, (int)(p.y + radius + 4.0f) + 1, 15, Fade(BLACK, 0.6f * alpha));
        Ui::TextBold(meters, (int)(p.x - (float)mw * 0.5f), (int)(p.y + radius + 4.0f), 15, Fade(WHITE, alpha));
        if ((marker.focus || chosen || ping) && inside)
        {
            const int tw = Ui::MeasureBold(marker.title, 15);
            const Rectangle pill = { p.x - (float)tw * 0.5f - 8.0f, p.y - radius - 28.0f, (float)tw + 16.0f, 22.0f };
            Ui::Fill(pill, Fade({ 20, 30, 43, 255 }, 0.8f));
            Ui::TextBold(marker.title, (int)pill.x + 8, (int)pill.y + 3, 15, MarkerColor(marker.kind));
        }
    }
}

void Game::DrawMission() const
{
    const bool cinematic = state == GameState::Airstrike;

    HudInfo info;
    info.provinceName = Provinces()[provinceIndex].name; // монгол нэр (Regions.cpp)
    info.coins = progress.coins;
    {
        // Өдөр шөнийн заагч: шөнө 0.63-0.955 (Environment::SetTimeOfDay-тэй ижил шилжилтийн дунд цэг)
        const float t = dayClock / kDayLength, nightStart = 0.63f, nightEnd = 0.955f;
        info.night = t >= nightStart && t < nightEnd;
        const float start = info.night ? nightStart : (t >= nightEnd ? nightEnd : nightEnd - 1.0f);
        const float length = info.night ? nightEnd - nightStart : 1.0f - (nightEnd - nightStart);
        info.phaseProgress = std::clamp((t - start) / length, 0.0f, 1.0f);
        info.phaseLeft = (1.0f - info.phaseProgress) * length * kDayLength;
    }
    info.missionKills = missionKills;
    info.ammo = arsenal.Ammo();
    info.magazine = arsenal.MagazineSize();
    info.reserve = ammoReserve;
    info.reloading = arsenal.IsReloading();
    static const char* const fighterSlots[] = { "1 ХУТГА", "2 ГАР БУУ", "3 АВТОМАТ", "4 ҮРЛЭН БУУ", "5 ГРАНАТ" };
    static const char* const sniperSlots[] = { "1 ХУТГА", "2 ГАР БУУ", "3 ДУРАНТ БУУ" };
    static const char* const heavySlots[] = { "1 ХУТГА", "2 ГАР БУУ", "3 АВТОМАТ", "4 ПУУЖИН", "5 ГРАНАТ" };
    info.weaponSlot = arsenal.CurrentSlot();
    info.slotNames = IsSniperMember(activeMember) ? sniperSlots : activeMember == 1 ? heavySlots : fighterSlots;
    info.slotCount = arsenal.SlotCount();
    for (int i = 0; i < info.slotCount && i < 8; ++i) info.slotWeapons[i] = (int)arsenal.SlotWeapon(i);
    info.scoped = camera.IsScoped() && state == GameState::Playing;
    info.scopeZoom = camera.ScopeZoom();
    info.hitMarker = hitMarker;
    if (state == GameState::Playing && !options.screenshotPath && !coopGuest && progress.tutorial < kTutorialSteps)
    {
        info.tutorial = TutorialText();
        info.tutorialStep = progress.tutorial;
        info.tutorialSteps = kTutorialSteps;
    }
    info.hitMarkerKind = hitMarkerKind;
    if (damageArrow > 0.0f)
    {
        // Цохиулсан зүг: газрын зурагтай ижил (дэлгэцийн дээш = камерын харж буй зүг)
        const float dx = damageFrom.x - player.Position().x, dz = damageFrom.z - player.Position().z, yaw = camera.Yaw();
        const float right = -dx * std::cos(yaw) + dz * std::sin(yaw), up = dx * std::sin(yaw) + dz * std::cos(yaw);
        info.damageArrow = damageArrow;
        info.damageAngle = std::atan2(right, up);
    }
    info.usesAmmo = arsenal.UsesAmmo() && arsenal.Current() != WeaponType::Grenade; // гранат хязгааргүй: тоо харуулахгүй
    info.showMagazine = arsenal.Current() != WeaponType::Grenade;
    info.showHelp = showHelp;
    info.touch = InTouchMode();
    for (int i = 0; i < 3; ++i) info.portraits[i] = portraits[i].texture;
    info.stance = player.GetStance() == Stance::Crouch ? "СУУСАН" : player.GetStance() == Stance::Prone ? "ХЭВТСЭН" : nullptr;

    // Баг: гурван гишүүний амь; элсүүлсэн цэргүүдийг тусад нь тоолно.
    for (int member = 0; member < kTeamSize; ++member)
    {
        HudInfo::TeamEntry& entry = info.team[member];
        entry.name = TeamMemberName(member);
        entry.active = member == activeMember;
        if (entry.active)
        {
            entry.health = (int)std::ceil(player.Health());
            entry.alive = player.IsAlive();
        }
        else
        {
            const int index = squad.FindMember(member);
            entry.alive = index >= 0 && squad.All()[(size_t)index].alive;
            entry.health = entry.alive ? (int)std::ceil(squad.All()[(size_t)index].health) : 0;
            if (entry.alive && squad.All()[(size_t)index].holding) entry.tag = "БАЙРАНДАА";
        }
        if (entry.active && holdMark[member]) entry.tag = "ЭНД БАЙНА";
    }
    for (const Soldier& soldier : squad.All())
    {
        if (soldier.member < 0)
        {
            ++info.squadTotal;
            info.squadAlive += soldier.alive;
        }
    }

    // Одоо хийх даалгавар: нэр, явц, хүртэлх зай
    char objectiveText[200] = "";
    char objectiveDetail[120] = "";
    char objectiveNext[200] = "";
    std::string objectiveHow;
    const int focus = mission.FocusObjective();
    if (focus >= 0)
    {
        LangSnprintf(objectiveText, sizeof(objectiveText), "%d / %d  %s", focus + 1, mission.ObjectiveCount(),
                      mission.Stage().objectives[(size_t)focus].title);
        const std::string progressText = mission.ProgressText(focus);
        const int meters = (int)mission.DistanceTo(focus, player.Position());
        if (progressText.empty()) LangSnprintf(objectiveDetail, sizeof(objectiveDetail), "%d м", meters);
        else LangSnprintf(objectiveDetail, sizeof(objectiveDetail), "%s    %d м", progressText.c_str(), meters);
        info.objective = objectiveText;
        info.objectiveDetail = objectiveDetail;
        const ObjectiveDef& focusDef = mission.Stage().objectives[(size_t)focus];
        info.objectiveKind = (int)KindOf(focusDef.type);
        objectiveHow = mission.HowTo(focus);
        info.objectiveHint = objectiveHow.c_str();
        info.objectiveProgress = mission.ProgressFraction(focus);
        for (int i = 0; i < mission.ObjectiveCount(); ++i)
        {
            if (i == focus || mission.State(i).status != ObjectiveStatus::Active) continue;
            LangSnprintf(objectiveNext, sizeof(objectiveNext), "+ %d. %s  ·  %d м", i + 1, mission.Stage().objectives[(size_t)i].title,
                          (int)mission.DistanceTo(i, player.Position()));
            info.objectiveNext = objectiveNext;
            break;
        }
    }
    else if (!mission.QuotaMet())
    {
        // Даалгаврууд биелсэн ч зомби үлдсэн
        info.objective = "Үлдсэн зомбийг устга";
    }
    info.hordeSmall = mission.QuotaSmall() - mission.KilledSmall();
    info.hordeBig = mission.QuotaBig() - mission.KilledBig();
    info.zombieSpeed = horde.SpeedMultiplier();
    if (!coopGuest && mission.GuardedObjective() >= 0)
    {
        info.guardSmall = mission.PoolLeft(mission.GuardedObjective(), false);
        info.guardBig = mission.PoolLeft(mission.GuardedObjective(), true);
    }
    if (coopGuest)
    {
        // Зочин: даалгавар, зомбины тоог хостоос
        info.objective = guestView.objective.empty() ? "Хосттой холбогдож байна..." : guestView.objective.c_str();
        info.objectiveDetail = guestView.detail.empty() ? nullptr : guestView.detail.c_str();
        info.hordeSmall = guestView.hordeSmall;
        info.hordeBig = guestView.hordeBig;
        info.zombieSpeed = guestView.zombieSpeed;
        static std::string selfName;
        selfName = PlayerName();
        // Зочин: өөрөө ба өөрийн хоёр дайчин (хост тооцоолдог), доор нь хостын чип
        info.teamCount = 1;
        info.team[0] = { selfName.c_str(), (int)std::ceil(player.Health()), player.IsAlive(), true };
        info.portraits[0] = portraits[std::clamp(activeMember, 0, 2)].texture;
        info.teamKeys[0] = "Та";
        for (const Net::SoldierState& s : guestView.soldiers)
        {
            if (!s.guest || info.teamCount >= 3 || s.member < 0) continue;
            info.team[info.teamCount] = { TeamMemberName(s.member), (int)std::ceil(s.health), s.alive != 0, false };
            info.portraits[info.teamCount] = portraits[std::clamp((int)s.member, 0, 2)].texture;
            info.teamKeys[info.teamCount] = InTouchMode() ? (info.teamCount == 1 ? "2" : "3") : ""; // компьютер: Tab (2, 3 нь зэвсэг)
            ++info.teamCount;
        }
        info.squadTotal = 0;
    }
    if (coopGuest || AnyGuest())
    {
        // Хамт тоглож буй бусад хүмүүс (унасан нь тэмдэгтэй)
        static std::string partnerChip;
        partnerChip.clear();
        ForEachOtherPlayer([&](const RemoteFigure& figure, const std::string& name, int who) {
            if (!partnerChip.empty()) partnerChip += ", ";
            partnerChip += name.empty() ? std::string(who == 0 ? "Хост" : "Найз") : name;
            if (!figure.alive) partnerChip += " (унасан)";
        });
        info.partnerName = partnerChip.c_str();
        info.partnerHealth = -1;
    }
    info.prompt = mission.Prompt();
    info.notice = mission.Notice();
    static char revivePrompt[96];
    if (soldierReviveTarget >= 0)
    {
        LangSnprintf(revivePrompt, sizeof(revivePrompt), "Босгож байна... %d%%  (дэргэд нь зогс)", (int)(100.0f * soldierRevive / 3.0f));
        info.prompt = revivePrompt;
    }
    static char recruitPrompt[96];
    if (inShop && !shopOpen && state == GameState::Playing)
    {
        LangSnprintf(recruitPrompt, sizeof(recruitPrompt), "%sДэлгүүр — сум, гранат, амь, цэрэг (%d зоос)",
                      InTouchMode() ? "" : "E — ", progress.coins);
        info.prompt = recruitPrompt;
    }
    if (recruitNoticeTimer > 0.0f && recruitNotice)
    {
        info.notice = recruitNotice;
    }

    static char downText[96];
    if (state == GameState::Playing && player.IsDowned())
    {
        // Унасан: нөхөд босгохыг хүлээнэ
        const float revive = squad.HostReviveProgress();
        info.banner = "УНАЛАА!";
        if (revive > 0.0f) LangSnprintf(downText, sizeof(downText), "Нөхөр чинь босгож байна... %d%%", (int)(revive / 3.0f * 100.0f));
        else LangSnprintf(downText, sizeof(downText), "%d сек дотор босгохгүй бол үхнэ — мөлхөж нуугдаж, гар буугаар хамгаал", (int)std::ceil(player.DownTimeLeft()));
        info.subBanner = downText;
    }
    else if (state == GameState::Playing && humanRevive > 0.0f)
    {
        LangSnprintf(downText, sizeof(downText), "Нөхрөө босгож байна... %d%%", (int)(humanRevive / 3.0f * 100.0f));
        info.subBanner = downText;
    }
    if (state == GameState::Lost)
    {
        Ui::Backdrop(0.66f);
        DrawRectangleGradientV(0, ViewHeight() / 2, ViewWidth(), ViewHeight() / 2, Fade(Ui::kDanger, 0.0f), Fade(Ui::kDanger, 0.22f));
        info.banner = "БАГ ЯЛАГДЛАА";
        info.subBanner = InTouchMode() ? "Зоос болон биелүүлсэн даалгаврууд хадгалагдана."
                                       : "Зоос болон биелүүлсэн даалгаврууд хадгалагдана.     ENTER — газрын зураг руу буцах";
    }

    // Унааны мэдээлэл: унаж яваа бол хурд ба гадаргуу, үгүй бол ойрын унааны санамж
    char rideText[256] = ""; // UTF-8 кирилл үсэг 2 байт
    if (garage.IsDriving())
    {
        const Vehicle& vehicle = garage.At(garage.Driven());
        const char* surface = garage.DrivenSurface() == Surface::Asphalt ? "ЗАСМАЛ ЗАМ"
                            : garage.DrivenSurface() == Surface::Dirt ? "ШОРООН ЗАМ" : "ХЭЭР ТАЛ";
        const bool horse = vehicle.type == VehicleType::Horse;
        const int condition = (int)std::ceil(100.0f * vehicle.health / SpecFor(vehicle.type).maxHealth);
        char status[64];
        if (horse) LangSnprintf(status, sizeof(status), "Амь %d%%", condition);
        else LangSnprintf(status, sizeof(status), "Бензин %d%%   Бүтэн %d%%", (int)std::ceil(vehicle.fuel * 100.0f), condition);
        LangSnprintf(rideText, sizeof(rideText),
                      InTouchMode() ? "%s  %d км/ц  %s   %s%s"
                                    : "%s  %d км/ц  %s   %s%s     F — буух",
                      SpecFor(vehicle.type).name, (int)(std::sqrt(vehicle.speed * vehicle.speed + vehicle.slip * vehicle.slip) * 3.6f), surface, status,
                      horse ? (InTouchMode() ? "     Жойстикийг бүрэн түлхэж давхина" : "     Shift — давхих") : "");
        if (IsHelicopter(vehicle.type))
        {
            // Нисдэг тэрэг: газрын гадаргуу, бензингүй; өндөр ба өндөр авах / газардах санамж
            const char* hint = InTouchMode() ? "" : vehicle.lift ? "     Space — газардах" : "     Space — өндөр авах   F — буух";
            LangSnprintf(rideText, sizeof(rideText), "%s  %d км/ц  Өндөр %d м   Бүтэн %d%%%s", SpecFor(vehicle.type).name,
                          (int)(std::fabs(vehicle.speed) * 3.6f), (int)vehicle.altitude, condition, hint);
        }
        info.rideText = rideText;
    }
    else if (gunnerVehicle >= 0)
    {
        const Vehicle& vehicle = garage.At(gunnerVehicle);
        const int condition = (int)std::ceil(100.0f * vehicle.health / SpecFor(vehicle.type).maxHealth);
        LangSnprintf(rideText, sizeof(rideText), InTouchMode() ? "%s  буудагч   Бүтэн %d%%" : "%s  буудагч   Бүтэн %d%%     Tab — жолоо авах   F — буух",
                      SpecFor(vehicle.type).name, condition);
        info.rideText = rideText;
    }
    else if (heliPassenger >= 0)
    {
        const Vehicle& vehicle = garage.At(heliPassenger);
        const int condition = (int)std::ceil(100.0f * vehicle.health / SpecFor(vehicle.type).maxHealth);
        LangSnprintf(rideText, sizeof(rideText), InTouchMode() ? "%s  буудагч   Өндөр %d м   Бүтэн %d%%" : "%s  буудагч   Өндөр %d м   Бүтэн %d%%     F — буух (газардсан үед)",
                      SpecFor(vehicle.type).name, (int)vehicle.altitude, condition);
        info.rideText = rideText;
    }
    else if (state == GameState::Playing && !InTouchMode())
    {
        const Interaction target = FindInteraction();
        if (target.crew >= 0)
        {
            info.rideText = "F — нисдэг тэргэнд буудагчаар суух";
        }
        else if (target.vehicle >= 0)
        {
            LangSnprintf(rideText, sizeof(rideText), "F — унах: %s", SpecFor(garage.At(target.vehicle).type).name);
            info.rideText = rideText;
        }
        else if (target.door >= 0)
        {
            info.rideText = world.IsDoorOpen(target.door) ? "F — хаалга хаах" : "F — хаалга нээх";
        }
        else if (target.passage >= 0)
        {
            info.rideText = PassageLabel(world.GetPassage(target.passage).kind, false, world.GetPassage(target.passage).rope);
        }
        else if (target.fence)
        {
            info.rideText = PassageLabel(PassageKind::FenceOver, false);
        }
    }

    std::vector<MapMarker> markers;
    CollectMapMarkers(markers); // даалгаврууд ба гэнэтийн үйл явдал (ачаа, зомбийн бөөгнөрөл, аврах хүн)

    // Хамтарсан тоглолт: газрын зураг дээр өөрийн ба эсрэг багийг ялгаж харуулна (тулаангүй үед нөгөө тоглогч
    // хамт тоглогч). Хост: зочин ба түүний баг; зочин: хост ба түүний баг (snapshot).
    std::vector<MapPerson> people;
    const bool together = coopGuest || AnyGuest() || squad.HasGuestTeam();
    if (together)
    {
        const bool versus = battleActive || hostGone;
        if (!coopGuest)
        {
            for (const Soldier& soldier : squad.All())
            {
                if (soldier.alive) people.push_back({ soldier.mover.position, versus && SoldierTeam(soldier) != OwnTeam(), false });
            }
            ForEachOtherPlayer([&](const RemoteFigure& figure, const std::string&, int who) {
                if (figure.alive) people.push_back({ figure.position, IsEnemy(who), true });
            });
        }
        else
        {
            for (size_t i = 0; i < hostSoldiers.size() && i < hostSoldierSide.size(); ++i)
            {
                if (!hostSoldiers[i].alive) continue;
                const bool enemyTeam = hostSoldierSide[i] == 1 || hostSoldierSide[i] == 3;
                people.push_back({ hostSoldiers[i].position, versus && enemyTeam, false });
            }
            ForEachOtherPlayer([&](const RemoteFigure& figure, const std::string&, int who) {
                if (figure.alive && (who > 0 || !hostGone)) people.push_back({ figure.position, hostGone || IsEnemy(who), true });
            });
        }
    }
    SetMapPeople(together ? &people : nullptr);
    struct ClearPeople { ~ClearPeople() { SetMapPeople(nullptr); } } clearPeople; // (people энэ функцээс гарахад устна)

    if (fullMap.IsOpen())
    {
        fullMap.SetMarkers(markers);
        fullMap.Draw(world, player, horde, squad, garage, medKits.Positions(), info.provinceName);
        return;
    }

    if (state == GameState::Won)
    {
        DrawMissionCompleted();
        return;
    }
    if (cinematic)
    {
        airstrike.DrawOverlay(); // кинонд HUD харуулахгүй
        return;
    }

    DrawCoinPopups();
    DrawObjectiveGuides();
    DrawMinimap(world, player, camera.Yaw(), horde, squad, garage, markers, medKits.Positions());
    {
        PROFILE_SCOPE("draw hud");
        DrawHud(config, player, info, showDebug);
    }
    mission.DrawBanner();
    mission.DrawBriefing();
    navigator.DrawHud(player.Position(), camera.Yaw());
    DrawCoopOverlay();
    DrawAllyTags();
    DrawFeed();
    DrawChat();
    DrawSeatChoice();
    if (roomPanelOpen) DrawRoomPanel();

    if (journalOpen)
    {
        mission.DrawJournal();
    }
    if (shopOpen)
    {
        DrawShopMenu();
    }
}

// ---------------------------------------------------------------- Дэлгүүр (даалгаврын үеийн)
namespace
{
    const char* ShopOfferName(ShopOffer offer)
    {
        switch (offer)
        {
        case ShopOffer::Ammo: return "Сум +500";
        case ShopOffer::Grenades: return "Гранат +4";
        case ShopOffer::Heal: return "Амь 100% (бүх баг)";
        case ShopOffer::Recruit: return "Цэрэг элсүүлэх (энэ тоглолтод)";
        default: return "";
        }
    }

    int ShopOfferCost(ShopOffer offer)
    {
        switch (offer)
        {
        case ShopOffer::Ammo: return kAmmoCost;
        case ShopOffer::Grenades: return kGrenadeCost;
        case ShopOffer::Heal: return kHealCost;
        case ShopOffer::Recruit: return kRecruitCost;
        default: return 0;
        }
    }
}

void Game::OpenShop()
{
    shopOpen = true;
    shopMessage = nullptr;
    EnableCursor();
}

void Game::CloseShop()
{
    shopOpen = false;
    LockCursor();
}

void Game::UpdateShopMenu()
{
    if (InKeyPressed(KEY_E))
    {
        CloseShop();
        return;
    }
    for (int i = 0; i < (int)ShopOffer::Count; ++i)
    {
        if (InKeyPressed(KEY_ONE + i) || (InMousePressed(MOUSE_BUTTON_LEFT) && CheckCollisionPointRec(InPointer(), ShopRow(i))))
        {
            BuyShopOffer(i);
            break;
        }
    }
}

void Game::BuyShopOffer(int index)
{
    const ShopOffer offer = (ShopOffer)index;
    const int cost = ShopOfferCost(offer);
    if (progress.coins < cost)
    {
        shopMessage = "ЗООС ХҮРЭЛЦЭХГҮЙ";
        return;
    }
    switch (offer)
    {
    case ShopOffer::Recruit:
    {
        if (coopGuest)
        {
            net.SendGuestRecruit(1); // хост зочны дэргэд үүсгэж, зочныг дагуулна
            shopMessage = "ШИНЭ ЦЭРЭГ БАГТ НЭГДЛЭЭ";
            break;
        }
        // Дэлгүүрийн дотор, хаалганы дэргэд гарч ирээд тоглогчийг дагана.
        const float angle = (float)(squad.Total() % 8) * 0.785f;
        Vector3 spot = { kShopCenter.x + std::sin(angle) * 2.0f, 0.0f, kShopCenter.y + 1.2f + std::cos(angle) * 0.8f };
        world.ResolveHorizontal(spot, 0.4f, 1.8f, 0.0f);
        spot.y = world.GroundHeight(spot.x, spot.z);
        squad.Add(spot, 0.0f);
        shopMessage = "ШИНЭ ЦЭРЭГ БАГТ НЭГДЛЭЭ";
        break;
    }
    case ShopOffer::Ammo:
        ammoReserve += kAmmoPack;
        shopMessage = "СУМ НЭМЭГДЛЭЭ";
        break;
    case ShopOffer::Grenades:
        for (Arsenal& memberArsenal : arsenals) memberArsenal.AddGrenades(4);
        arsenal.AddGrenades(4);
        shopMessage = "ГРАНАТ НЭМЭГДЛЭЭ";
        break;
    case ShopOffer::Heal:
    {
        bool hurt = player.Health() < player.MaxHealth();
        for (const Soldier& soldier : squad.All())
        {
            hurt = hurt || (soldier.member >= 0 && soldier.alive && soldier.health < soldier.maxHealth);
        }
        if (coopGuest)
        {
            // Зочны AI гишүүд хост дээр: snapshot-ын амиар шалгаж, хостод дүүргүүлнэ
            for (const Net::SoldierState& s : guestView.soldiers)
            {
                hurt = hurt || (s.guest && s.member >= 0 && s.alive && s.health < player.MaxHealth() - 0.5f);
            }
            if (hurt) net.SendGuestHeal();
        }
        if (!hurt)
        {
            shopMessage = "Багийн амь аль хэдийн дүүрэн";
            return;
        }
        player.Heal(player.MaxHealth());
        for (Soldier& soldier : squad.All())
        {
            if (soldier.member >= 0 && soldier.alive) soldier.health = soldier.maxHealth;
        }
        shopMessage = "АМЬ 100% БОЛЛОО";
        break;
    }
    default:
        return;
    }
    progress.coins -= cost;
    Save();
}

void Game::DrawShopMenu() const
{
    Ui::Backdrop(0.6f);

    const int count = (int)ShopOffer::Count;
    const Rectangle first = ShopRow(0), last = ShopRow(count - 1);
    const Rectangle panel = { first.x - 20.0f, kShopTop - 96.0f, kShopPanelWidth, last.y + last.height - kShopTop + 172.0f };
    Ui::Panel(panel, { Ui::kPanelSolid.r, Ui::kPanelSolid.g, Ui::kPanelSolid.b, 246 });
    Ui::CornerBrackets(panel, Ui::kAccent, 16.0f, 2.0f);
    Ui::Header(panel.x + 20.0f, panel.y + 16.0f, panel.width - 140.0f, "ДЭЛГҮҮР",
               "Зомби алж олсон зоосоор: тоглолт дуусахад зоос, авсан юм алга болно", 28);
    Ui::Chip(TextFormat("%d", progress.coins), (int)(panel.x + panel.width) - 20, (int)panel.y + 22, Ui::kAccent, Ui::kAccent, true);

    const Vector2 pointer = InPointer();
    for (int i = 0; i < count; ++i)
    {
        const ShopOffer offer = (ShopOffer)i;
        const Rectangle row = ShopRow(i);

        // Үнэ, боломжтой эсэх
        const bool maxed = false;
        const int cost = ShopOfferCost(offer);
        const bool affordable = progress.coins >= cost;

        const bool hover = !InTouchMode() && CheckCollisionPointRec(pointer, row);
        Ui::MenuRow(row, hover && affordable, hover && !affordable);
        Ui::KeyBadge(TextFormat("%d", i + 1), (int)row.x + 12, (int)row.y + 13, 16, affordable ? Ui::kAccent : Ui::kTextDim);
        Ui::TextDisplay(ShopOfferName(offer), (int)row.x + 54, (int)row.y + 13, 21, affordable ? Ui::kText : Ui::kTextDim);
        const char* price = maxed ? "MAX" : TextFormat("%d", cost);
        const int priceWidth = Ui::MeasureBold(price, 22);
        Ui::TextBold(price, (int)(row.x + row.width) - 18 - priceWidth, (int)row.y + 13, 22,
                     maxed ? Ui::kGood : affordable ? Ui::kAccent : Ui::kDanger);
        if (!maxed) Ui::Coin({ row.x + row.width - 34.0f - (float)priceWidth, row.y + row.height * 0.5f }, 9.0f);
    }

    const int footerY = (int)(last.y + last.height) + 16;
    if (shopMessage)
    {
        Ui::TextBold(shopMessage, (int)panel.x + 20, footerY, 20, Ui::kAccent);
    }
    const char* help = InTouchMode() ? "Мөрийг товшиж авна" : "1–4 эсвэл товшиж авна    E / ESC — хаах";
    Ui::Text(help, (int)panel.x + 20, footerY + 30, 16, Ui::kTextDim);
}

void Game::DrawMissionCompleted() const
{
    const int width = ViewWidth();
    const int height = ViewHeight();
    const Color gold = { 250, 214, 70, 255 };
    const Color text = { 236, 232, 220, 255 };
    auto centered = [&](const char* line, int y, int size, Color color) {
        UiTextShadow(line, (width - UiMeasure(line, size)) / 2, y, size, color);
    };

    // Ялалтын дэлгэц: бараан хөх дэвсгэр, дээрээс алтан гэрэлтэлт, гарчгийн фонт, үзүүлэлтийн карт
    Ui::Backdrop(0.86f);
    DrawRectangleGradientV(0, 0, width, height / 2, Fade(Ui::kAccent, 0.10f), Fade(Ui::kAccent, 0.0f));
    for (int gx = 40; gx < width; gx += 40) DrawRectangle(gx, 0, 1, height, Fade(WHITE, 0.02f));
    Ui::DrawIcon(Ui::Icon::MissionComplete, { (float)width * 0.5f - 30.0f, 34.0f, 60.0f, 60.0f });
    {
        const char* kicker = "ДААЛГАВАР БИЕЛЛЭЭ";
        Ui::TextDisplay(kicker, (width - Ui::MeasureDisplay(kicker, 15, 0.3f)) / 2, 104, 15, Ui::kGood, 0.3f);
        const char* headline = "АЙМАГ ЧӨЛӨӨЛӨГДЛӨӨ";
        const int w = Ui::MeasureDisplay(headline, 52, 0.06f);
        Ui::TextDisplay(headline, (width - w) / 2 + 2, 130, 52, Fade(BLACK, 0.6f), 0.06f);
        Ui::TextDisplay(headline, (width - w) / 2, 128, 52, gold, 0.06f);
        DrawRectangleGradientH(width / 2 - 160, 192, 160, 2, Fade(gold, 0.0f), gold);
        DrawRectangleGradientH(width / 2, 192, 160, 2, gold, Fade(gold, 0.0f));
    }

    char line[200];
    LangSnprintf(line, sizeof(line), "%s  ·  ҮЕ %02d / %02d", mission.Stage().provinceName, provinceIndex + 1,
                  (int)Provinces().size());
    Ui::TextDisplay(line, (width - Ui::MeasureDisplay(line, 26, 0.06f)) / 2, 210, 26, text, 0.06f);

    LangSnprintf(line, sizeof(line), "Биелүүлсэн даалгавар: %d / %d", mission.CompletedCount(), mission.ObjectiveCount());
    centered(line, 262, 20, Ui::kTextDim);

    if (helpedHost)
    {
        LangSnprintf(line, sizeof(line), "Та %s-д тусалж аймгийг чөлөөллөө", hostName.empty() ? "хост" : hostName.c_str());
    }
    else LangSnprintf(line, sizeof(line), "Ганцаарчилсан тоглолт: Gold өөрчлөгдөхгүй");
    centered(line, 300, 20, gold);
    if (lastReward > 0)
    {
        Ui::DrawIcon(Ui::Icon::Reward, { (float)(width - UiMeasure(line, 20)) * 0.5f - 34.0f, 297.0f, 26.0f, 26.0f });
    }

    if (Account::ServerShop())
    {
        LangSnprintf(line, sizeof(line), "Gold: %d", Account::Gold());
        centered(line, 330, 20, text);
    }

    // Тоглолтын үзүүлэлт (хамтдаа бол хоёулангийнх, MVP)
    const int statsTop = Account::ServerShop() ? 380 : 352;
    DrawMatchStats(statsTop);
    const int nextY = statsTop + 84 + 28 * OtherStatsCount();

    // Дараагийн нээгдэх үе (зочинд: өөрийн аймаг нээгдээгүй тул)
    const int next = provinceIndex + 1;
    if (helpedHost)
    {
        centered("Энэ аймагт өөрөө тоглох бол газрын зургаас нээнэ үү", nextY, 24, { 150, 220, 150, 255 });
    }
    else if (next < (int)Provinces().size())
    {
        LangSnprintf(line, sizeof(line), "Дараагийн үе нээгдлээ: %s (%02d / %02d)", StageFor(next).provinceName, next + 1,
                      (int)Provinces().size());
        centered(line, nextY, 28, { 150, 220, 150, 255 });
    }
    else
    {
        centered("Монгол улс бүрэн чөлөөлөгдлөө!", nextY, 30, { 150, 220, 150, 255 });
    }

    {
        // Үндсэн үйлдэл (ENTER / товших — үйл ажиллагаа нь хэвээр Game::Update-д)
        const Rectangle button = { (float)width * 0.5f - 170.0f, (float)nextY + 52.0f, 340.0f, 52.0f };
        Ui::Button(button, InTouchMode() ? "ГАЗРЫН ЗУРАГ РУУ" : "ENTER — ГАЗРЫН ЗУРАГ РУУ", Ui::ButtonKind::Primary,
                   CheckCollisionPointRec(InPointer(), button), 20);
    }
}

void Game::SendMyStats()
{
    if (!net.Connected()) return;
    net.SendStats(myStats.kills, myStats.headshots, myStats.revives, myStats.downs, myStats.Accuracy()); // (0: хост / зочныг хост дамжуулна)
}

int Game::OtherStatsCount() const
{
    int count = 0;
    for (const OtherStats& other : otherStats) count += other.known ? 1 : 0;
    return count;
}

void Game::DrawMatchStats(int y) const
{
    // Хүснэгт: нэр | устгасан | толгойд | босгосон | унасан | оновчлол ; хамтдаа бол оноо ихтэй нь MVP
    const float width = std::min(720.0f, (float)ViewWidth() - 40.0f);
    const float left = ((float)ViewWidth() - width) * 0.5f;
    const char* const headers[] = { "", "Устгасан", "Толгойд", "Босгосон", "Унасан", "Оновчлол" };
    const float columns[] = { 0.0f, 0.34f, 0.48f, 0.62f, 0.76f, 0.90f };
    const Color dim = { 170, 190, 175, 255 }, gold = { 250, 214, 70, 255 };
    const int others = OtherStatsCount();
    Ui::Panel({ left, (float)y - 8.0f, width, 72.0f + 28.0f * (float)others }, { 20, 30, 43, 230 });
    for (int c = 1; c < 6; ++c)
    {
        const int w = Ui::Measure(headers[c], 15);
        Ui::Text(headers[c], (int)(left + width * columns[c]) - w / 2, y, 15, dim);
    }
    // MVP: хамгийн их оноотой (тэнцвэл өөрөө)
    int bestScore = myStats.Score(), mvpWho = -1;
    for (int i = 0; i <= Net::kMaxGuests; ++i)
    {
        if (otherStats[i].known && otherStats[i].stats.Score() > bestScore)
        {
            bestScore = otherStats[i].stats.Score();
            mvpWho = i;
        }
    }
    auto row = [&](const char* name, const MatchStats& s, int accuracy, bool mvp, int ry) {
        Ui::TextBold(name, (int)left + 16, ry, 19, mvp && others > 0 ? gold : WHITE);
        if (mvp && others > 0)
        {
            const int w = Ui::MeasureBold(name, 19);
            const Rectangle badge = { left + 24.0f + (float)w, (float)ry + 1.0f, 44.0f, 20.0f };
            Ui::Fill(badge, gold);
            Ui::TextBold("MVP", (int)badge.x + 7, (int)badge.y + 2, 15, { 30, 30, 20, 255 });
        }
        const int values[] = { 0, s.kills, s.headshots, s.revives, s.downs, accuracy };
        for (int c = 1; c < 6; ++c)
        {
            const char* text = c == 5 ? TextFormat("%d%%", values[c]) : TextFormat("%d", values[c]);
            const int w = Ui::MeasureBold(text, 19);
            Ui::TextBold(text, (int)(left + width * columns[c]) - w / 2, ry, 19, WHITE);
        }
    };
    row("Чи", myStats, myStats.Accuracy(), mvpWho < 0, y + 26);
    int rowY = y + 56;
    for (int i = 0; i <= Net::kMaxGuests; ++i)
    {
        const OtherStats& other = otherStats[i];
        if (!other.known) continue;
        row(other.name.empty() ? "Найз" : other.name.c_str(), other.stats, other.stats.accuracy, mvpWho == i, rowY);
        rowY += 28;
    }
}

TouchState Game::MakeTouchState() const
{
    static const char* const fighterWeapons[] = { "ХУТГА", "ГАР БУУ", "АВТОМАТ", "ҮРЛЭН БУУ", "ГРАНАТ" };
    static const char* const sniperWeapons[] = { "ХУТГА", "ГАР БУУ", "ДУРАНТ БУУ" };
    static const char* const heavyWeapons[] = { "ХУТГА", "ГАР БУУ", "АВТОМАТ", "ПУУЖИН", "ГРАНАТ" };

    TouchState touch;
    touch.minimapSize = MinimapSize();
    if (paused)
    {
        touch.screen = TouchScreen::Pause;
        return touch;
    }
    if (state == GameState::Map)
    {
        // Данс, төлбөрийн цонх: газрын зургийн товчлуургүй (цонх өөрөө товшилтыг уншина)
        touch.screen = Account::Blocking() || characterSelectOpen || mapScreen.DialogOpen() ? TouchScreen::Pause : TouchScreen::CampaignMap;
        return touch;
    }
    if (state != GameState::Playing)
    {
        touch.screen = TouchScreen::Result;
        return touch;
    }
    if (seatChoice >= 0 || chatOpen)
    {
        // Тоглолтын дундах цонх (хуягт машины суудал, чат): товшилт камер эргүүлэхгүй, цонхны товчинд очно
        touch.screen = TouchScreen::Pause;
        return touch;
    }
    if (ChatAvailable()) touch.tapZones[touch.tapZoneCount++] = ChatButtonRect();
    touch.screen = journalOpen ? TouchScreen::Journal
                 : shopOpen    ? TouchScreen::Shop
                 : fullMap.IsOpen() ? TouchScreen::FullMap : TouchScreen::Gameplay;

    touch.weaponCount = arsenal.SlotCount();
    touch.weaponNames = IsSniperMember(activeMember) ? sniperWeapons : activeMember == 1 ? heavyWeapons : fighterWeapons;
    touch.weaponCurrent = arsenal.CurrentSlot();
    for (int i = 0; i < touch.weaponCount && i < 8; ++i) touch.weaponTypes[i] = (int)arsenal.SlotWeapon(i);
    touch.sniper = arsenal.Current() == WeaponType::Sniper;
    touch.driving = garage.IsDriving();
    touch.helicopter = garage.IsDriving() && IsHelicopter(garage.At(garage.Driven()).type)
                           ? (garage.At(garage.Driven()).lift ? 2 : 1) : 0;
    touch.aimAssist = config.touchAimAssist;
    touch.firstPerson = progress.firstPerson;
    touch.joinRequest = joinRequestPending && !coopGuest;
    touch.showHold = RideVehicle() < 0;
    touch.showOrders = !coopGuest;
    touch.holdMarked = holdMark[activeMember];
    touch.stance = player.GetStance() == Stance::Crouch ? 1 : player.GetStance() == Stance::Prone ? 2 : 0;

    for (int i = 0; i < 3; ++i) touch.teamTiles[i] = HudTeamTile(i);
    for (int member = 0; member < kTeamSize; ++member)
    {
        TouchState::Member& entry = touch.team[member];
        entry.name = TeamMemberName(member);
        entry.active = member == activeMember;
        if (entry.active)
        {
            entry.health = (int)std::ceil(player.Health());
            entry.alive = player.IsAlive();
        }
        else
        {
            const int index = squad.FindMember(member);
            entry.alive = index >= 0 && squad.All()[(size_t)index].alive;
            entry.health = entry.alive ? (int)std::ceil(squad.All()[(size_t)index].health) : 0;
        }
    }

    // Нөхцөлт үйлдлүүд: унаа / хаалга (F), даалгаврын объект (E)
    if (RideVehicle() >= 0)
    {
        touch.useLabel = garage.At(RideVehicle()).type == VehicleType::Horse ? "МОРИНООС БУУХ"
                       : IsHelicopter(garage.At(RideVehicle()).type) ? "ТЭРГЭНЭЭС БУУХ" : "УНААНААС БУУХ";
        touch.useVehicle = true;
        touch.useVehicleKind = (int)garage.At(RideVehicle()).type;
    }
    else
    {
        const Interaction interaction = FindInteraction();
        if (interaction.crew >= 0)
        {
            touch.useLabel = "БУУДАГЧААР СУУХ";
            touch.useVehicle = true;
            touch.useVehicleKind = (int)VehicleType::Helicopter;
        }
        else if (interaction.vehicle >= 0)
        {
            const VehicleType type = garage.At(interaction.vehicle).type;
            touch.useLabel = type == VehicleType::Horse ? "МОРЬ УНАХ" : "УНААНД СУУХ";
            touch.useVehicle = true;
            touch.useVehicleKind = (int)type;
        }
        else if (interaction.door >= 0) touch.useLabel = world.IsDoorOpen(interaction.door) ? "ХААЛГА ХААХ" : "ХААЛГА НЭЭХ";
        else if (interaction.passage >= 0)
        {
            touch.useLabel = PassageLabel(world.GetPassage(interaction.passage).kind, true, world.GetPassage(interaction.passage).rope);
        }
        else if (interaction.fence) touch.useLabel = PassageLabel(PassageKind::FenceOver, true);
    }
    if (mission.Prompt())
    {
        touch.actLabel = "ҮЙЛДЭЛ ХИЙХ";
    }
    if (inShop)
    {
        touch.actLabel = "ДЭЛГҮҮР";
    }
    return touch;
}

void Game::DrawCoinPopups() const
{
    const Camera3D& view = camera.Get();
    const Vector3 forward = Vector3Normalize(Vector3Subtract(view.target, view.position));
    for (const CoinPopup& popup : coinPopups)
    {
        // Дээшээ хөвж, сүүлийн хэсэгт бүдгэрнэ; эхэндээ бага зэрэг томорч "үсэрнэ".
        const Vector3 world = { popup.position.x, popup.position.y + popup.age * 1.1f, popup.position.z };
        const Vector3 toPopup = Vector3Subtract(world, view.position);
        const float distance = Vector3Length(toPopup);
        if (Vector3DotProduct(toPopup, forward) < 0.5f || distance > 90.0f) continue; // камерын ард эсвэл хол
        Vector2 screen = ViewWorldToScreen(world, view);
        // Эхэндээ томорч "үсрээд" (overshoot), дээшээ удааширч хөвж, сүүлдээ бүдгэрнэ.
        const float t = std::min(1.0f, popup.age / 0.22f);
        const float pop = t < 1.0f ? 0.5f + 0.75f * t - 0.25f * t * t * 3.0f * (1.0f - t) : 1.0f;
        const float alpha = popup.age < 1.0f ? 1.0f : std::max(0.0f, 1.0f - (popup.age - 1.0f) / 0.4f);
        screen.y -= 26.0f * (1.0f - std::exp(-popup.age * 2.5f));
        const int size = (int)(std::clamp(30.0f - distance * 0.2f, 18.0f, 30.0f) * std::max(0.5f, pop));
        const bool big = popup.coins >= 20; // том зомби, аварга: илүү тод
        const char* text = TextFormat("+%d", popup.coins);
        const int textWidth = Ui::MeasureBold(text, size);
        const float coinRadius = (float)size * 0.46f;
        const float padX = (float)size * 0.32f, gap = (float)size * 0.22f;
        const float width = padX * 2.0f + coinRadius * 2.0f + gap + (float)textWidth;
        const float height = (float)size * 1.36f;
        const Rectangle pill = { screen.x - width * 0.5f, screen.y - height * 0.5f, width, height };
        Ui::Fill(pill, Fade({ 14, 12, 8, 255 }, 0.62f * alpha));
        Ui::Stroke(pill, big ? 2.0f : 1.2f, Fade(Ui::kAccent, (big ? 0.9f : 0.55f) * alpha));
        Ui::Coin({ pill.x + padX + coinRadius, screen.y }, coinRadius, alpha);
        const int textX = (int)(pill.x + padX + coinRadius * 2.0f + gap);
        const int textY = (int)(screen.y - (float)size * 0.56f);
        Ui::TextBold(text, textX + 1, textY + 2, size, Fade(BLACK, 0.6f * alpha));
        Ui::TextBold(text, textX, textY, size, Fade(big ? Color{ 255, 214, 90, 255 } : Color{ 255, 226, 120, 255 }, alpha));
    }
}

void Game::Draw() const
{
    BeginDrawing();
    const bool mission = state != GameState::Map;
    bool post = false;
    if (mission)
    {
        if (InTouchMode()) RenderPortraits(); // (сүүдрээс өмнө: сүүдрийг арилгадаг)
        // 3D-г HUD-аас тусад нь текстурт зурж, өнгө засан (bloom, vignette) дэлгэцэнд гаргана.
        {
            PROFILE_SCOPE("draw shadows");
            RenderShadows();
        }
        const bool lowRes = renderScale < 0.999f;
        const int sceneWidth = lowRes ? std::max(160, (int)((float)ViewWidth() * renderScale)) : ViewWidth();
        const int sceneHeight = lowRes ? std::max(90, (int)((float)ViewHeight() * renderScale)) : ViewHeight();
        post = environment.BeginScene(sceneWidth, sceneHeight, lowRes);
        if (post)
        {
            DrawMissionScene();
            environment.EndScene();
        }
    }
    ViewBegin();
    if (!mission)
    {
        mapScreen.Draw(progress);
        DrawCoopMap();
        mapScreen.DrawConfirm(progress);
        DrawUpdateBanner();
        if (endDialog.open) DrawEndDialog();
        if (codeEntryOpen) DrawCodeEntry();
        if (roomBrowserOpen) DrawRoomBrowser();
        if (characterSelectOpen) DrawCharacterSelect();
        Account::Draw();
        // Хувилбар: build хийсэн цаг (аль хувилбар ажиллаж байгааг ялгахад; build бүрд шинэчлэгдэнэ)
        const char* build = TextFormat("Хувилбар: %s", BuildStamp());
        UiText(build, ViewWidth() - UiMeasure(build, 14) - 12, ViewHeight() - 22, 14, Fade(WHITE, 0.55f));
    }
    else
    {
        if (post) environment.DrawScene();
        else DrawMissionScene();
        DrawMission();
    }
    if (paused) DrawPauseMenu();
    InDrawTouch(touchState);
    ViewEnd();
    EndDrawing();
    FrameYield(); // хөтөч: зургийг дэлгэцэнд гаргана
}


// ---------------------------------------------------------------- Хамтарсан тоглолт (Wi-Fi)

namespace
{
    const float kCoopSendInterval = 1.0f / 20.0f; // snapshot, дүрийн байдлын давтамж
    const float kCoopViewRadius = 150.0f;          // зочинд илгээх зомбины хүрээ
    const float kGuestRespawnTime = 5.0f;
}

void Game::SetNotice(const std::string& text, float seconds)
{
    noticeText = text;
    recruitNotice = noticeText.c_str();
    recruitNoticeTimer = seconds;
}

std::string Game::PlayerName() const
{
    const std::string name = Account::Name(); // бүртгэлтэй нэр
    if (!name.empty()) return name;
    return std::string("Тоглогч ") + std::to_string(progress.netTag);
}

void Game::UpdateRemoteFigure(RemoteFigure& figure, const Net::AvatarState& state, float dt, bool snap)
{
    // Хурд: өмнөх мэдээнээс хойш явсан зай (дараагийн мэдээ хүртэл урагш таамаглана)
    // Хугацаа: илгээсэн цагуудын зөрүү (ирэх хугацааны савлагаа хурдыг огцом өөрчилдөггүй); хуучин бол ирсэн цаг
    const float sentGap = figure.sentAt >= 0.0f && state.sentAt > 0.0f ? state.sentAt - figure.sentAt : figure.sinceUpdate;
    if (state.sentAt > 0.0f && figure.sentAt >= 0.0f && sentGap <= 0.0f && !snap) return; // хуучин (дарааллаас хоцорсон) мэдээ
    figure.sentAt = state.sentAt;
    // Жигд хөдөлгөөний буфер (хамгийн сүүлийн 8 мэдээ)
    if (snap)
    {
        figure.sampleCount = 0;
        figure.renderTime = -1.0f;
    }
    if (state.sentAt > 0.0f)
    {
        if (figure.sampleCount == 8)
        {
            for (int i = 1; i < 8; ++i) figure.samples[i - 1] = figure.samples[i];
            --figure.sampleCount;
        }
        figure.samples[figure.sampleCount++] = { state.sentAt, state.position, state.facing };
    }
    if (!snap && sentGap > 0.01f && sentGap < 0.5f && (state.flags & Net::kAlive))
    {
        Vector3 velocity = Vector3Scale(Vector3Subtract(state.position, figure.target), 1.0f / sentGap);
        velocity.y = 0.0f;
        const float speed = Vector3Length(velocity);
        if (speed > 40.0f) velocity = Vector3Scale(velocity, 40.0f / speed);
        figure.velocity = Vector3Lerp(figure.velocity, velocity, 0.6f);
    }
    else
    {
        figure.velocity = { 0.0f, 0.0f, 0.0f };
    }
    figure.sinceUpdate = 0.0f;
    figure.target = state.position;
    figure.targetFacing = state.facing;
    figure.speed = state.speed;
    figure.targetAimPitch = state.aimPitch;
    figure.held = state.held;
    figure.member = state.member;
    figure.skin = state.leaderSkin;
    const bool wasAlive = figure.alive, wasDowned = (figure.flags & Net::kDowned) != 0;
    figure.flags = state.flags;
    figure.alive = (state.flags & Net::kAlive) != 0;
    figure.health = std::max(0.0f, state.health);
    figure.healthMax = std::max(figure.healthMax, figure.health);
    if (wasAlive && !figure.alive)
    {
        // Яг одоо үхэв: үхэх хөдөлгөөн (унасан байсан бол хэвтсэн хэвээр)
        figure.deadTime = 0.0f;
        figure.deathStyle = wasDowned ? 3 : (uint8_t)GetRandomValue(0, kDeathStyles - 1);
    }
    figure.aiming = (state.flags & Net::kAiming) != 0;
    figure.vehicle = (state.flags & Net::kRiding) ? state.vehicle : -1;
    // Үсрэлт: хурдтай явж буй (машин, нисдэг тэрэг) дүр хоцроосон байрлалаасаа хол байх нь хэвийн тул зайг хурдаар нэмнэ
    // (өмнө нь 60 км/ц-ээс хурдан унааг кадр бүр "үсрүүлж" чичрүүлдэг байв)
    if (snap || Vector3Distance(figure.position, figure.target) > 6.0f + Vector3Length(figure.velocity) * 0.5f)
    {
        figure.position = figure.target;
        figure.synced = false; // үсэрсэн (өөр цэрэг байж магадгүй): хуучин сумыг зурахгүй
        // Буфер: зөвхөн энэ мэдээ (өмнөхийн хооронд шилжүүлэхгүй)
        if (figure.sampleCount > 0)
        {
            figure.samples[0] = figure.samples[figure.sampleCount - 1];
            figure.sampleCount = 1;
        }
        figure.renderTime = -1.0f;
    }
    ShowRemoteShots(figure, state.shots, state.shotEnd);
    (void)dt;
}

void Game::ShowRemoteShots(RemoteFigure& figure, uint8_t shots, Vector3 shotEnd)
{
    // Шинэ сум бүрд: амнаас туссан цэг рүү сумны мөр, амны гал; дүр нь ухарч, буугаа онилно.
    const int fresh = figure.synced ? (uint8_t)(shots - figure.shots) : 0;
    figure.shots = shots;
    figure.synced = true;
    if (fresh <= 0 || !figure.alive) return;

    figure.facing = figure.targetFacing; // буудах зүг рүү шууд эргэнэ
    const Vector3 muzzle = HumanoidLocalToWorld(figure.position, figure.facing, HumanoidMuzzleFor((HeldItem)figure.held));
    const Vector3 direction = Vector3Normalize(Vector3Subtract(shotEnd, muzzle));
    for (int i = 0; i < std::min(fresh, 3); ++i)
    {
        tracers.Add(muzzle, shotEnd, (HeldItem)figure.held == HeldItem::Sniper ? RAYWHITE : YELLOW);
        Audio::Play((HeldItem)figure.held == HeldItem::Sniper ? Sfx::Sniper : (HeldItem)figure.held == HeldItem::Pistol ? Sfx::Pistol
                    : (HeldItem)figure.held == HeldItem::Shotgun ? Sfx::Shotgun : Sfx::Rifle, muzzle, 0.8f);
    }
    particles.Flash(muzzle, direction);
    figure.recoil = 1.0f;
    figure.aimTimer = 1.2f;
    // Хост: нөгөө тоглогчийн буун дуунд ч ойр орчмын зомби сэрнэ (тулаанд нууцаар явах, дайсныг зомби руу татах)
    if (!coopGuest) horde.AlertAround(figure.position, 95.0f);
}

void Game::AdvanceRemoteFigure(RemoteFigure& figure, float dt) const
{
    figure.sinceUpdate += dt;
    if (!figure.alive) figure.deadTime += dt;
    const int n = figure.sampleCount;
    if (n >= 2)
    {
        // Жигд хөдөлгөөн: илгээгчийн цагаар 0.1 с хоцроож, тэр мөчийн хоёр мэдээний хооронд шилжүүлнэ (сүлжээний
        // савлагаа харагдахгүй). Цаг хэт зөрвөл шууд тааруулна, бага зөрөөг аажим.
        constexpr float kDelay = 0.1f;
        const float latest = figure.samples[n - 1].t, wanted = latest - kDelay;
        if (figure.renderTime < 0.0f || std::fabs(figure.renderTime - wanted) > 0.5f) figure.renderTime = wanted;
        else figure.renderTime += dt + (wanted - figure.renderTime) * std::min(1.0f, 1.5f * dt);
        const float t = figure.renderTime;
        Vector3 position = figure.samples[0].position;
        float facing = figure.samples[0].facing;
        if (t >= latest)
        {
            // Дараагийн мэдээ хоцорсон: сүүлийн хурдаар 0.15 с хүртэл урагш
            const RemoteFigure::Sample& a = figure.samples[n - 2];
            const RemoteFigure::Sample& b = figure.samples[n - 1];
            const float gap = std::max(0.01f, b.t - a.t);
            const float ahead = std::min(t - latest, 0.15f);
            position = Vector3Add(b.position, Vector3Scale(Vector3Subtract(b.position, a.position), ahead / gap));
            facing = b.facing;
        }
        else
        {
            for (int i = 0; i + 1 < n; ++i)
            {
                const RemoteFigure::Sample& a = figure.samples[i];
                const RemoteFigure::Sample& b = figure.samples[i + 1];
                if (t < a.t || t > b.t) continue;
                const float k = (t - a.t) / std::max(0.001f, b.t - a.t);
                position = Vector3Lerp(a.position, b.position, k);
                facing = a.facing + std::remainder(b.facing - a.facing, 2.0f * PI) * k;
                break;
            }
        }
        figure.position = position;
        figure.facing += std::remainder(facing - figure.facing, 2.0f * PI) * std::min(1.0f, 20.0f * dt);
    }
    else
    {
        // Хуучин хувилбартай тоглогч (илгээсэн цаггүй): урагш таамаглана
        const Vector3 predicted = Vector3Add(figure.target, Vector3Scale(figure.velocity, std::min(figure.sinceUpdate, 0.25f)));
        figure.position = Vector3Lerp(figure.position, predicted, std::min(1.0f, 15.0f * dt));
        figure.facing += std::remainder(figure.targetFacing - figure.facing, 2.0f * PI) * std::min(1.0f, 12.0f * dt);
    }
    figure.walk += dt * HumanoidGaitRate(figure.speed);
    figure.aimPitch += (figure.targetAimPitch - figure.aimPitch) * std::min(1.0f, 14.0f * dt);
    figure.recoil = std::max(0.0f, figure.recoil - dt * 9.0f);
    figure.aimTimer = std::max(0.0f, figure.aimTimer - dt);
}

void Game::DrawRemoteFigure(const RemoteFigure& figure, const HumanoidLook& baseLook) const
{
    HumanoidLook look = baseLook;
    look.held = (HeldItem)figure.held;
    HumanoidPose pose;
    // Унаан дээр: суудал дээр сууна (бүхээгтэй унаанд харагдахгүй).
    Vector3 seat;
    float facing = 0.0f, seatHeading = 0.0f;
    const int seatStyle = RemoteSeat(figure, seat, facing, seatHeading);
    if (figure.alive && seatStyle == 6)
    {
        // Хуягт машины пулемётын ард зогсож, хоёр гараараа бариулаас нь барина (өөрийн буу харагдахгүй)
        look.held = HeldItem::None;
        const int gunVehicle = figure.seatVehicle >= 0 ? figure.seatVehicle : figure.vehicle;
        const Vector3 feet = { seat.x, seat.y - 0.9f, seat.z };
        float gunnerFacing = figure.facing;
        Vector3 grips[2] = { feet, feet };
        if (gunVehicle >= 0 && gunVehicle < garage.Count())
        {
            gunnerFacing = garage.At(gunVehicle).turretYaw;
            grips[0] = garage.TurretGrip(gunVehicle, 0);
            grips[1] = garage.TurretGrip(gunVehicle, 1);
        }
        DrawHumanoid(feet, gunnerFacing, 1.0f, MakeGunnerPose(feet, gunnerFacing, grips, (float)GetTime()), look);
        return;
    }
    if (figure.alive && seatStyle > 0)
    {
        if (seatStyle == 3 || seatStyle == 5) return;
        pose = MakeSoldierPose(0.0f, 0.0f, true, (float)GetTime(), figure.recoil, look.held);
        const bool saddle = seatStyle == 2, bed = seatStyle == 4;
        pose.hip[0] = pose.hip[1] = saddle ? 34.0f : bed ? 82.0f : 74.0f;
        pose.knee[0] = pose.knee[1] = saddle ? 46.0f : bed ? 60.0f : 84.0f;
        pose.legSpread = saddle ? 24.0f : bed ? 6.0f : 13.0f;
        pose.lean += saddle ? 4.0f : bed ? 0.0f : 14.0f;
        pose.bob = 0.0f;
        pose.seated = true;
        pose.aim = figure.aiming || figure.aimTimer > 0.0f ? 1.0f : 0.0f;
        pose.seatTwist = std::remainder(seatHeading - facing, 2.0f * PI) * RAD2DEG;
        if (figure.vehicle >= 0 && figure.vehicle < garage.Count() && !(figure.flags & Net::kPassenger))
        {
            // Нөгөө тоглогч жолоодож байна: зүүн гар жолоо барина.
            bool reins = false;
            const Vector3 rein = garage.ReinWorld(figure.vehicle, reins);
            if (reins)
            {
                const Vector3 d = Vector3Subtract(rein, { seat.x, seat.y - 0.9f, seat.z });
                const float sn = std::sin(facing), cs = std::cos(facing);
                pose.rein = 1.0f;
                pose.reinPoint = { d.x * cs - d.z * sn, d.y - pose.bob, d.x * sn + d.z * cs };
            }
        }
        DrawHumanoid({ seat.x, seat.y - 0.9f, seat.z }, facing, 1.0f, pose, look, true);
        return;
    }
    DrawRemoteWalker(figure, look);
}

int Game::RemoteSeat(const RemoteFigure& figure, Vector3& seat, float& facing, float& seatHeading) const
{
    int seatStyle = figure.seatStyle;
    seat = Vector3Add(figure.position, figure.seatOffset);
    facing = figure.facing;
    seatHeading = facing;
    if (!figure.alive) return 0;
    if (seatStyle > 0 && figure.seatVehicle >= 0 && figure.seatVehicle < garage.Count())
    {
        // Цэрэг: өөрийн унааны хуулбар дээрх суудал (хоцролтгүй)
        const Vehicle& vehicle = garage.At(figure.seatVehicle);
        seat = HumanoidLocalToWorld(vehicle.position, vehicle.heading, figure.seatLocal);
        // (нисдэг тэрэгний хаалганы буудагч гадагш харж сууна: бие бүхэлдээ харах зүгт)
        seatHeading = IsHelicopter(vehicle.type) ? figure.facing : vehicle.heading;
        facing = seatHeading + std::clamp(std::remainder(figure.facing - seatHeading, 2.0f * PI), -2.1f, 2.1f);
    }
    else if (figure.alive && figure.vehicle >= 0 && figure.vehicle < garage.Count())
    {
        const Vehicle& vehicle = garage.At(figure.vehicle);
        seatStyle = SpecFor(vehicle.type).enclosed ? 3 : vehicle.type == VehicleType::Horse ? 2 : 1;
        seat = garage.SeatWorld(figure.vehicle, (figure.flags & Net::kPassenger) != 0);
        seatHeading = vehicle.heading;
        if (IsHelicopter(vehicle.type) && (figure.flags & Net::kPassenger))
        {
            seatStyle = 1; // нисдэг тэрэгний буудагч: хажуугийн хаалганд харагдана
            int who = -1;
            ForEachOtherPlayer([&](const RemoteFigure& other, const std::string&, int index) {
                if (&other == &figure) who = index;
            });
            seat = garage.HelicopterSeat(figure.vehicle, who >= 0 ? HeliSeatOf(figure.vehicle, who) : 2, seatHeading);
        }
        if (vehicle.type == VehicleType::Armored && (figure.flags & Net::kPassenger)) seatStyle = 6; // пулемётын ард
        // Онилж буудаж байвал бие тэр зүг рүү (±120 градус), үгүй бол суудлын зүгт.
        const bool aiming = figure.aiming || figure.aimTimer > 0.0f;
        facing = aiming ? seatHeading + std::clamp(std::remainder(figure.facing - seatHeading, 2.0f * PI), -2.1f, 2.1f)
                        : seatHeading;
    }
    return seatStyle;
}

bool Game::RemoteBody(const RemoteFigure& figure, Vector3& feet, float& facing, BodyPosture& posture) const
{
    Vector3 seat;
    float seatHeading = 0.0f;
    const int style = RemoteSeat(figure, seat, facing, seatHeading);
    if (style == 3 || style == 5) return false; // бүхээг дотор: сум унаанд тусна
    if (style > 0)
    {
        feet = { seat.x, seat.y - 0.9f, seat.z };
        posture = BodyPosture::Seated;
        if (style == 6)
        {
            posture = BodyPosture::Stand; // хуягт машины пулемётын ард зогссон
            const int gunVehicle = figure.seatVehicle >= 0 ? figure.seatVehicle : figure.vehicle;
            if (gunVehicle >= 0 && gunVehicle < garage.Count()) facing = garage.At(gunVehicle).turretYaw;
        }
        return true;
    }
    feet = figure.position;
    facing = figure.facing;
    posture = (figure.flags & Net::kDowned) ? BodyPosture::Downed
            : (figure.flags & Net::kProne)  ? BodyPosture::Prone
            : (figure.flags & Net::kCrouch) ? BodyPosture::Crouch : BodyPosture::Stand;
    return true;
}

void Game::DrawRemoteWalker(const RemoteFigure& figure, HumanoidLook look) const
{
    HumanoidPose pose;
    if (!figure.alive)
    {
        pose = MakeSoldierPose(0.0f, 0.0f, true, (float)GetTime(), 0.0f, look.held);
        ApplyDeathPose(pose, figure.deadTime, figure.deathStyle);
    }
    else
    {
        pose = MakeSoldierPose(figure.walk, figure.speed / config.walkSpeed, true, (float)GetTime(), figure.recoil, look.held);
        pose.speed = figure.speed;
        pose.aim = figure.aiming || figure.aimTimer > 0.0f ? 1.0f : 0.0f;
        pose.aimPitch = figure.aimPitch * RAD2DEG;
        pose.crouch = (figure.flags & Net::kCrouch) ? 1.0f : 0.0f;
        pose.prone = (figure.flags & Net::kProne) ? 1.0f : 0.0f;
        // Унасан: (унасан тоглогч prone байдалтай ч) нуруугаараа хэвтэнэ, алхах/онилох хөдөлгөөнгүй
        if (figure.flags & Net::kDowned) ApplyDownedPose(pose, (float)GetTime());
        else
        {
            // Сэлж байна: сүлжээгээр дамжуулахгүй, байрлалын усны гүнээс (тоглогч, цэрэг өөрсдөө ижил дүрмээр хөвнө)
            const float depth = world.WaterDepth(figure.position.x, figure.position.z);
            const float bed = world.GroundHeight(figure.position.x, figure.position.z);
            if (depth > World::kSwimDepth && figure.position.y < bed + depth - kSwimSink + 0.3f)
            {
                ApplySwimPose(pose, (float)GetTime(), figure.speed);
            }
        }
    }
    DrawBlobShadow(figure.position, 0.5f);
    DrawHumanoid(figure.position, figure.facing, 1.0f, pose, look, true);
}

Net::AvatarState Game::LocalAvatar() const
{
    Net::AvatarState state;
    state.position = player.Position();
    state.facing = player.Facing();
    state.aimPitch = player.AimPitch();
    state.speed = player.HorizontalSpeed();
    state.held = (uint8_t)player.Held();
    state.member = (uint8_t)activeMember;
    state.leaderSkin = (uint8_t)progress.leaderSkin; // нөгөө тоглогч энэ дүрээр харна
    state.sentAt = (float)GetTime();
    state.flags = (uint8_t)((player.IsAlive() ? Net::kAlive : 0) | (player.GetStance() == Stance::Crouch ? Net::kCrouch : 0) |
                            (player.GetStance() == Stance::Prone ? Net::kProne : 0) |
                            (player.Recoil() > 0.5f ? Net::kFired : 0) | (player.IsRiding() ? Net::kRiding : 0) |
                            (player.IsDowned() ? Net::kDowned : 0) |
                            ((InTouchMode() ? InMouseDown(MOUSE_BUTTON_RIGHT) : aimToggled) ? Net::kAiming : 0));
    state.health = player.Health();
    state.shots = localShots;
    state.shotEnd = localShotEnd;
    if (garage.IsDriving())
    {
        const Vehicle& vehicle = garage.At(garage.Driven());
        state.vehicle = (int16_t)garage.Driven();
        state.vehiclePosition = vehicle.position;
        state.vehicleHeading = vehicle.heading;
        state.vehicleSpeed = vehicle.speed;
        state.vehicleSteer = vehicle.steer;
        state.vehicleHealth = vehicle.wrecked ? 0.0f : vehicle.health;
    }
    else if (gunnerVehicle >= 0)
    {
        state.vehicle = (int16_t)gunnerVehicle; // унааг AI жолооч жолоодно (хост тооцно): зөвхөн суудал
        state.flags |= Net::kPassenger;
    }
    else if (heliPassenger >= 0)
    {
        state.vehicle = (int16_t)heliPassenger; // нөгөө тоглогчийн нисдэг тэргэнд буудагч (суудал 2)
        state.flags |= Net::kPassenger;
    }
    return state;
}

void Game::StartCoopGuest(int province)
{
    guestStage = StageSave{}; // хостын ахиц StageSync-ээр ирнэ
    guestWeatherSynced = false;
    guestSetupSent = false;
    guestSwitchTimer = 0.0f;
    StartMission(province, &guestStage);
    coopGuest = true;
    guestPlaced = false;
    // Дахин холбогдсон: өмнөх байрлал, амь, сум, зоосоо авна (байрлуулахдаа, доор)
    guestResume = GuestResume{};
    if (resumingCoop)
    {
        resumingCoop = false;
        GuestResume r;
        const std::string saved = WebSessionLoad("coopResumeState");
        if (std::sscanf(saved.c_str(), "%f %f %f %f %f %d %d %d", &r.position.x, &r.position.y, &r.position.z, &r.facing, &r.health,
                        &r.ammo, &r.coins, &r.kills) == 8 && r.health > 0.0f)
        {
            r.valid = true;
            guestResume = r;
        }
    }
    guestRespawnTimer = 0.0f;
    squad.Reset(0, player.Position(), world); // зочин ганцаараа: AI цэрэггүй
    horde.Clear();
    horde.SetPuppet(true);
    hostFigure = RemoteFigure{};
    for (OtherPlayer& other : otherPlayers) other = OtherPlayer{};
    hostSoldiers.clear();
    hostSoldierSide.clear();
    guestView = Net::Snapshot{};
    battleActive = (Account::CurrentRoomRole() == Account::RoomRole::Guest && !Account::RoomCoop()) || options.battleTest;
    hostGone = false;
    skirmish = false;
    roomMode = RoomMode::Coop;
    if (battleActive) SetDuelTeams();
    else std::fill(std::begin(playerTeam), std::end(playerTeam), (uint8_t)0);
    if (battleActive) TraceLog(LOG_INFO, "BATTLE: joined as guest");
    TraceLog(LOG_INFO, "STEP: guest_joined province %d, host %s (%s)", province + 1, hostName.c_str(),
             battleActive ? "battle" : "co-op");
    SetNotice(battleActive ? "ТУЛААН! Хостын үндсэн 3 дайчныг ал"
              : Account::RoomCoop() ? TextFormat("ХАМТ ТОГЛОЛТ: үеийг хамт давбал хүн бүр %d Gold", Account::CoopReward())
                                    : "ХАМТАРСАН ТОГЛОЛТ ЭХЭЛЛЭЭ", 3.5f);
    if (guestResume.valid) SetNotice("ХАМТ ТОГЛОЛТ РУУГАА БУЦЛАА", 3.0f);
}

void Game::SaveCoopResume(float dt)
{
    coopResumeTimer -= dt;
    if (coopResumeTimer > 0.0f) return;
    coopResumeTimer = 2.0f;
    // Найзтай хамт тоглож буй зочин (тулаан биш): тасалбар ба одоогийн цаг (хуудсыг refresh хийвэл энэ үлдэнэ)
    if (coopGuest && net.Connected() && !battleActive && !net.JoinedTicket().empty())
    {
        WebSessionStore("coopResume", TextFormat("%s|%.0f", net.JoinedTicket().c_str(), WebNowMs()));
        if (guestPlaced && player.IsAlive())
        {
            const Vector3 p = player.Position();
            WebSessionStore("coopResumeState", TextFormat("%.2f %.2f %.2f %.3f %.1f %d %d %d", p.x, p.y, p.z, player.Facing(), player.Health(),
                                                          ammoReserve, progress.coins, missionKills));
        }
    }
}

std::string Game::CoopResumeTicket() const
{
    const double now = WebNowMs();
    if (now <= 0.0) return std::string(); // (хөтөч биш)
    const std::string saved = WebSessionLoad("coopResume");
    const size_t bar = saved.rfind('|');
    if (bar == std::string::npos || bar == 0) return std::string();
    const double savedAt = std::atof(saved.c_str() + bar + 1);
    // Хост тоглолтоо үргэлжлүүлж байвал (ижил тасалбартай өрөө) 10 минутын дотор буцаж нэгдэнэ
    if (now - savedAt > 10.0 * 60.0 * 1000.0) return std::string();
    return saved.substr(0, bar);
}

namespace
{
    // Газрын зургийн дэлгэц өргөн дэлгэцэд голлоно (src/Campaign.cpp MapShift-тэй ижил): хамтын тоглолтын самбар ч хамт
    float MapScreenShift() { return (float)std::max(0, (ViewWidth() - 1280) / 2); }
}

Rectangle Game::ResumeButtonRect() const
{
    // Газрын зургийн доод хэсэгт (тэмдэглэгээний хажууд), тод
    return { 330.0f + MapScreenShift(), 514.0f, 560.0f, 36.0f };
}

void Game::LeaveCoop(bool leaveRoom)
{
    WebSessionStore("coopResume", ""); // зориуд гарсан / холбогдож чадаагүй: дахин холбогдох товч гарахгүй
    WebSessionStore("coopResumeState", "");
    resumingCoop = false;
    if (leaveRoom && Account::CurrentRoomRole() == Account::RoomRole::Guest) Account::LeaveRoom(); // барьцаа суллагдана
    net.Stop();
    coopGuest = false;
    ResetGuests();
    waitingForReply = false;
    horde.SetPuppet(false);
}

void Game::UpdateNetwork(float dt)
{
    if (!net.Available()) return;
    // Нэвтэрсний дараа бүртгэлтэй нэр хайлтын жагсаалт, нэгдэх хүсэлт, хариуд харагдана
    if (net.LocalName() != PlayerName()) net.SetName(PlayerName());

    // Газрын зураг дээр: зочин болох гэж ойролцоох тоглолтыг хайна. Даалгаврын үед: хост болж хүсэлт хүлээнэ.
    if (state == GameState::Map)
    {
        if (net.GetRole() == Net::Role::Host) net.Stop();
        if (net.GetRole() != Net::Role::Guest || waitingForReply) net.Discover(dt);
        if (waitingForReply)
        {
            waitTimer -= dt;
            if (waitTimer <= 0.0f)
            {
                TraceLog(LOG_INFO, "STEP: join_failed no_reply: the host did not answer in time (relay %s)",
                         net.Connected() ? "connected" : "not connected");
                LeaveCoop();
                coopStatus = "Хариу ирсэнгүй";
            }
        }
    }
    else if (state == GameState::Playing && !coopGuest)
    {
        // Frame бүрд: дотоод сүлжээ, relay өрөө хоёуланг нээлттэй байлгана (сервер хүрэхгүй бол дахин оролдоно).
        if (net.GetRole() != Net::Role::Host) net.StopDiscovery();
        if (!Account::Enabled())
        {
            net.SetTicket(""); // туршилтын горим: дотоод сүлжээ, кодоор
            net.StartHosting(provinceIndex);
        }
        else if (Account::CurrentRoomRole() == Account::RoomRole::Host)
        {
            net.SetTicket(Account::RoomTicket()); // нээлттэй өрөө: зочин урилгагүй орно
            net.StartHosting(provinceIndex);
        }
        else if (net.GetRole() == Net::Role::Host)
        {
            net.Stop(); // ганцаарчилсан: хэн ч орж ирэхгүй
        }
    }

    if (netStopTimer > 0.0f && state != GameState::Map)
    {
        // Тулаанд ялагдсан хост: BattleOver зочинд хүрсний дараа relay-ийн өрөөг шинэ хостод үлдээнэ
        netStopTimer -= dt;
        if (state != GameState::Playing && !coopGuest) SendHostSnapshot(dt); // (эцсийн байдлыг зочин харна)
        if (netStopTimer <= 0.0f && !coopGuest)
        {
            net.Stop();
            ResetGuests();
        }
    }

    netEvents.clear();
    net.Poll(netEvents);
    SaveCoopResume(dt);
    if (net.Reconnecting() && (coopGuest || AnyGuest()) && state != GameState::Map)
    {
        // Нөгөө тал тасарсан / чимээгүй: тоглолт хэвээр, буцаж ирэхийг хүлээнэ (Net: kResumeGrace)
        SetNotice(TextFormat("Холболт тасарлаа — хүлээж байна (%d с)", net.ReconnectSecondsLeft()), 1.2f);
    }
    for (const Net::Event& event : netEvents)
    {
        GuestPeer& peer = guests[std::clamp(event.slot, 0, Net::kMaxGuests - 1)];
        const int actor = coopGuest ? std::clamp(event.player, 0, Net::kMaxGuests) : event.slot + 1; // who (ForEachOtherPlayer)
        // Хост: нэгдээгүй зочны мессежийг хаяна (хүсэлтээс бусад)
        if (net.GetRole() == Net::Role::Host && event.type != Net::Msg::JoinRequest && !peer.joined)
        {
            if (event.type == Net::Msg::Leave)
            {
                if (joinRequestPending && event.slot == pendingSlot) joinRequestPending = false;
                pendingJoins.erase(std::remove_if(pendingJoins.begin(), pendingJoins.end(),
                                                  [&](const PendingJoin& join) { return join.slot == event.slot; }),
                                   pendingJoins.end());
            }
            continue;
        }
        if (net.GetRole() == Net::Role::Host && event.type == Net::Msg::JoinRequest && !CanTakeGuest(event.slot, event.coop))
        {
            net.AnswerJoin(event.slot, false, provinceIndex); // (тулаан: өөр зочин хүлээгдэж эсвэл тоглож байна)
            continue;
        }
        switch (event.type)
        {
        // ---- Хост ----
        case Net::Msg::JoinRequest:
            if (event.version != Net::kProtocolVersion)
            {
                // Өөр хувилбартай тоглогч: өгөгдөл таарахгүй тул нэгдүүлэхгүй
                net.AnswerJoin(event.slot, false, provinceIndex);
                SetNotice(event.text + ": тоглоомын хувилбар өөр — бүгд шинэчилнэ үү", 3.5f);
            }
            else if (state == GameState::Playing && !coopGuest && !battleActive && event.coop && !joinRequestPending &&
                     ReturningGuest(event.slot, event.text))
            {
                // Ижил найз буцаж ирлээ (хуудсаа refresh хийсэн, тасарсан г.м.): асуулгүй, багийг нь хэвээр
                TraceLog(LOG_INFO, "STEP: guest_returned %s", event.text.c_str());
                for (int i = 0; i < Net::kMaxGuests; ++i)
                {
                    if (IsGuestReturning(i, event.slot, event.text)) ResetGuest(i);
                }
                joinRequestPending = true;
                pendingSlot = event.slot;
                joinRequester = event.text;
                joinCoop = true;
                AcceptGuest();
            }
            else if (state == GameState::Playing && !coopGuest)
            {
                // (ялагдсан зочин гарч амжаагүй байхад, эсвэл тэр өөрөө шууд дахин нэгдэж байна: relay үүнийг сүлжээний
                // дахин холболт гэж үзэж болно, гэвч энэ бол шинэ тулаан)
                if (guestDefeated && BattleGuest().active) ResetGuest(guestSlot);
                // Давхар хүсэлт (зочин дахин илгээсэн): нэг удаа л
                const bool queued = (joinRequestPending && pendingSlot == event.slot) ||
                                    std::any_of(pendingJoins.begin(), pendingJoins.end(),
                                                [&](const PendingJoin& join) { return join.slot == event.slot; });
                if (!queued) pendingJoins.push_back({ event.slot, event.text, event.coop });
                PumpJoinQueue();
            }
            else
            {
                net.AnswerJoin(event.slot, false, provinceIndex);
            }
            break;
        case Net::Msg::GuestState:
            // Газрын зургаас хэт хол (хуурамч): хаяна
            if (std::fabs(event.avatar.position.x) > 1.0e5f || std::fabs(event.avatar.position.z) > 1.0e5f ||
                event.avatar.position.y < -2000.0f || event.avatar.position.y > 10000.0f)
                break;
            peer.health = event.avatar.health;
            if (battleActive)
            {
                // Тулаан: зочны мэдэгдсэн амь хостын тооцооноос их бол (хохирлоо хасаагүй) хостынхоор. ~3 секунд (20/с)
                // дараалан илүү мэдэгдвэл хуурамч: тулаанд унасанд тооцно. (Сүлжээний хоцролтоос болох зөрүүнд тэсвэртэй.)
                // (Саяхан амь нь сэргэсэн: өмнөх амьтай мессеж замд явж байж магадгүй тул тооцоог шинээр эхлүүлнэ.
                // Эс бөгөөс тэр мессеж тооцоог бууруулж, зочны шинэ амь "хуурамч" болж унасанд тооцогддог.)
                if (peer.shadow < 0.0f || GetTime() < peer.healthResyncUntil) peer.shadow = event.avatar.health;
                if (event.avatar.health <= peer.shadow + 0.25f * peer.memberHealth)
                {
                    peer.shadow = std::min(peer.shadow, event.avatar.health);
                    peer.suspicion = 0;
                }
                else
                {
                    peer.health = peer.shadow;
                    if (++peer.suspicion > 60 && !peer.forcedDown)
                    {
                        peer.forcedDown = true;
                        TraceLog(LOG_INFO, "BATTLE: guest reports %.0f hp, host counts %.0f: treated as down", event.avatar.health,
                                 peer.shadow);
                    }
                }
            }
            UpdateRemoteFigure(peer.figure, event.avatar, dt, !peer.active);
            peer.state = event.avatar;
            if (!peer.active)
            {
                TraceLog(LOG_INFO, "COOP: first state from the guest (battle %d, guest team %d)", (int)battleActive,
                         (int)squad.HasGuestMembers());
                TraceLog(LOG_INFO, "STEP: guest_arrived %s%s (slot %d)", peer.name.c_str(), peer.rejoined ? " (rejoined)" : "", event.slot);
                rosterDirty = true;
                // Сервер: зочин тоглоомоор холбогдож ертөнцөд ирлээ (тулаан тоологдоно; хариунд зочны цэрэг, амь)
                if (Account::CurrentRoomRole() == Account::RoomRole::Host) Account::ConfirmGuest(net.SlotPlayer(event.slot));
            }
            if (peer.rejoined)
            {
                peer.rejoined = false;
                ResumeGuestBody(event.slot);
                peer.active = true;
                break;
            }
            peer.active = true; // буудлагыг UpdateRemoteFigure тоолуураар харуулна
            {
                // Зочны жолоодож буй унааг энд хөдөлгөнө (хост, түүний баг сууж чадахгүй). Зочин зорчигч / буудагч
                // (хостын нисдэг тэрэг, AI жолоочтой унаа) бол унааг хөдөлгөхгүй: түүний төлөвт унааны байрлал байхгүй
                // (0, 0, 0) тул хост нисдэг тэрэгнээсээ буумагц тэрэг эхлэх цэг рүү "үсэрч" алга болдог байв.
                const int vehicle = event.avatar.vehicle;
                const bool drives = !(event.avatar.flags & Net::kPassenger);
                const int next = drives && vehicle >= 0 && vehicle < garage.Count() && vehicle != garage.Driven() ? vehicle : -1;
                if (peer.vehicle >= 0 && peer.vehicle != next) garage.ClearRemote(peer.vehicle);
                peer.vehicle = next;
                if (peer.vehicle >= 0)
                {
                    garage.SetRemote(peer.vehicle, event.avatar.vehiclePosition, event.avatar.vehicleHeading,
                                     event.avatar.vehicleSpeed, event.avatar.vehicleSteer, true);
                    garage.SetRemoteOwner(peer.vehicle, event.slot);
                    garage.SyncHealth(peer.vehicle, event.avatar.vehicleHealth); // зочин өөрийн унааг тооцно
                }
            }
            break;
        case Net::Msg::GuestDoor:
            if (!coopGuest && (int)event.id < world.DoorCount()) world.SetDoorOpen((int)event.id, event.accepted);
            break;
        case Net::Msg::GuestPickup:
            // Хайрцаг байсан бол (хост түрүүлж аваагүй) зочны амь дүүрнэ: давхар тооцоог шинэчилнэ
            if (!coopGuest && medKits.RemoveNear(event.position, 2.5f)) peer.ResetHealthCheck();
            break;
        case Net::Msg::Projectile:
            // Нөгөө тоглогчийн гранат, пуужин: зөвхөн харагдана (хохирлыг шидсэн тал / хост тооцно).
            if (event.id == 1) grenades.Launch(event.position, event.velocity, true);
            else grenades.Throw(event.position, event.velocity, true);
            if (!coopGuest)
            {
                net.Except(event.slot); // бусад зочид ч харна
                net.SendProjectile((int)event.id, event.position, event.velocity);
            }
            break;
        case Net::Msg::AirstrikeStart:
            if (coopGuest && state == GameState::Playing)
            {
                journalOpen = false;
                shopOpen = false;
                fullMap.Close();
                airstrike.Start(event.position, event.radius);
                airstrike.SetSkippable(false);
                state = GameState::Airstrike;
            }
            break;
        case Net::Msg::GuestHit:
        {
            int coins = 0;
            Vector3 at = {};
            // Толгойд: нэг сумаар (зомбины төрлөөс үл хамаарна); биед: хамгийн хүчтэй зэвсгийн дээд түвшнээс их биш
            float amount = event.amount;
            if (!AllowGuestHit(event.slot, amount, event.headshot ? kHeadshotDamage : 600.0f)) break;
            if (horde.DamageById(event.id, amount, coins, at))
            {
                net.To(event.slot);
                net.SendKillReward(coins, at);
            }
            break;
        }
        case Net::Msg::GuestBarrel:
        {
            float amount = event.amount;
            if (AllowGuestHit(event.slot, amount, 600.0f)) barrels.Damage((int)event.id, amount);
            break;
        }
        case Net::Msg::GuestBlast:
        {
            // Гранат, пуужин: хохирол, радиус нь тэдгээрийн дээд хэмжээ; хэт олон дэлбэрэлтийг хаяна
            if (peer.blastTokens < 1.0f) break;
            peer.blastTokens -= 1.0f;
            const float radius = std::clamp(event.radius, 0.0f, std::max(kGrenadeRadius, kRocketRadius));
            const float amount = std::clamp(event.amount, 0.0f, std::max(kGrenadeMaxDamage, kRocketMaxDamage));
            horde.Explode(event.position, radius, amount);
            barrels.Blast(event.position, radius);
            particles.Explosion(event.position);
            break;
        }

        // ---- Зочин ----
        case Net::Msg::JoinReply:
            waitingForReply = false;
            if (event.version != Net::kProtocolVersion)
            {
                TraceLog(LOG_INFO, "STEP: join_failed version: host protocol %d, this game %d", (int)event.version,
                         (int)Net::kProtocolVersion);
                LeaveCoop();
                coopStatus = "Хостын тоглоомын хувилбар өөр — хоёр төхөөрөмждөө шинэ хувилбар суулгана уу";
            }
            else if (event.accepted)
            {
                hostName = event.text;
                StartCoopGuest(event.province);
            }
            else
            {
                TraceLog(LOG_INFO, "STEP: join_failed rejected: the host refused the request");
                LeaveCoop();
                coopStatus = "Хүсэлтийг татгалзлаа";
            }
            break;
        case Net::Msg::GuestKick:
            // Зочин: энэ төхөөрөмж хэт удаан ачаалсан тул хост хүлээхээ болив (сервер төлбөрийг буцаана)
            if (coopGuest)
            {
                TraceLog(LOG_WARNING, "COOP: the host stopped waiting for this guest");
                TraceLog(LOG_INFO, "STEP: guest_kicked (loading took too long)");
                LeaveCoop();
                coopStatus = "Ачаалал хэт удаан байсан тул хост хүлээхээ болив. Орох төлбөр буцна";
                if (state == GameState::Playing || state == GameState::Airstrike) ReturnToMap();
            }
            break;
        case Net::Msg::GuestDamage:
            // Сөрөг: амийн дээд хэмжээний хувь (унаагаар дайрсан)
            if (coopGuest) player.TakeDamage(event.amount < 0.0f ? -event.amount * player.MaxHealth() : event.amount);
            break;
        case Net::Msg::VehicleHit:
        {
            // Нөгөө тал манай тооцдог унаанд оносон (хост: зочны мэдэгдлийг хязгаарлана)
            float amount = event.amount;
            if (!coopGuest && !AllowGuestHit(event.slot, amount, 1000.0f)) break;
            if ((int)event.id >= garage.Count() || amount <= 0.0f || amount >= 5000.0f) break;
            if (!coopGuest && garage.At((int)event.id).remote)
            {
                // Өөр зочны жолоодож буй унаа: тэр тооцно
                const int driver = garage.At((int)event.id).remoteOwner;
                if (driver != event.slot && net.SlotConnected(driver))
                {
                    net.To(driver);
                    net.SendVehicleHit((int)event.id, amount);
                }
                break;
            }
            garage.Damage((int)event.id, amount);
            break;
        }
        case Net::Msg::WorldEvent:
            if (coopGuest)
            {
                if (event.province <= 1) events.AddCrate((uint16_t)event.id, event.position, event.amount);
                else events.AddMarker(event.position, 120.0f);
                ShowWorldEvent(event.province, event.position);
            }
            break;
        case Net::Msg::Revive:
        {
            if (!coopGuest && event.player > 0)
            {
                // Зочин өөр зочныг босгов: нэг багийнх, дэргэд нь байвал тэр зочинд дамжуулна. Хостын тооцоо ч босно
                // (эс бөгөөс босгосон зочны амь "хуурамч" гэж тооцогдож, тулаанд унасанд орно).
                const int downed = event.player - 1;
                if (downed >= Net::kMaxGuests || !guests[downed].active || IsEnemyOf(event.slot + 1, event.player) ||
                    HorizontalDistance(peer.figure.position, guests[downed].figure.position) > 8.0f) break;
                guests[downed].ResetHealthCheck();
                guests[downed].forcedDown = false;
                net.To(downed);
                net.SendRevive(event.player);
                break;
            }
            // Нөгөө тал (эсвэл хостын AI дайчин) дэргэд байгаа үед л: хүссэн үедээ өөрийгөө босгохоос
            bool near = false;
            ForEachOtherPlayer([&](const RemoteFigure& other, const std::string&, int) {
                near = near || HorizontalDistance(player.Position(), other.position) < 4.0f;
            });
            for (const RemoteFigure& soldier : hostSoldiers)
            {
                near = near || (coopGuest && HorizontalDistance(player.Position(), soldier.position) < 4.0f);
            }
            if (!near) break;
            if (!coopGuest) peer.ResetHealthCheck(); // (хост: зочныг манай дайчин босгосныг доор тооцно)
            if (player.IsDowned())
            {
                player.Revive(0.3f);
                SetNotice("НӨХӨР ЧИНЬ БОСГОЛОО!", 2.0f);
            }
            break;
        }
        case Net::Msg::CrateTaken:
            if (!coopGuest)
            {
                // Хост: зочин хайрцаг авахыг хүслээ. Хост түрүүлж аваагүй бол зочных.
                if (events.RemoveCrate((uint16_t)event.id))
                {
                    net.To(event.slot);
                    net.SendCrateGrant((int)event.id);
                    net.Except(event.slot); // бусад зочдын дэлгэцээс алга болно
                    net.SendCrateTaken((int)event.id);
                    peer.ResetHealthCheck(); // (зочны амь 40% нэмэгдэнэ)
                }
            }
            else
            {
                events.RemoveCrate((uint16_t)event.id); // хост түрүүлж авсан
                requestedCrates.erase(std::remove(requestedCrates.begin(), requestedCrates.end(), (int)event.id),
                                      requestedCrates.end());
            }
            break;
        case Net::Msg::CrateGrant:
            // Зочин: хост хайрцгийг надад олголоо
            if (coopGuest && events.RemoveCrate((uint16_t)event.id)) GiveCrateReward();
            requestedCrates.erase(std::remove(requestedCrates.begin(), requestedCrates.end(), (int)event.id), requestedCrates.end());
            break;
        case Net::Msg::SoldierLost:
            // Зочин: хост дээр манай Gold-ийн цэрэг үхэв
            if (coopGuest && event.id > 0)
            {
                if (Account::ServerShop()) Account::LoseSoldiers((int)event.id);
                else progress.soldiers = std::max(0, progress.soldiers - (int)event.id);
                SetNotice("Gold-оор авсан цэрэг үхлээ — цэргийн тоо хасагдлаа", 2.5f);
            }
            break;
        case Net::Msg::GuestHitHuman:
            // Хост: зочин манай тоглогч эсвэл багийн дайчинд оносон (элсүүлсэн цэрэгт тусахгүй)
            if (!coopGuest && battleActive)
            {
                // Хамгийн хүчтэй сум (дурантай буу, дээд түвшин, толгойд 4 дахин): ~2040. Сөрөг: унаагаар (дээд хэмжээний хувь)
                // Хүнд оносон мэдэгдэл зомбиныхоос тусдаа хязгаартай (үрлэн буу нэг буудахад 8 мэдэгдэл)
                if (peer.humanTokens < 1.0f) break;
                peer.humanTokens -= 1.0f;
                float amount = event.amount;
                if (!(amount == amount)) break; // NaN
                amount = std::clamp(amount, -2100.0f, GuestHumanDamageCap(event.slot));
                if (amount < 0.0f) amount = std::max(amount, -0.5f);
                else amount *= PvpScale(); // хүн хоорондын хохирол (Team.h); тулааны эхэнд 0
                const bool share = amount < 0.0f;
                // Бай: буудагчийн эсрэг багийнх байх ёстой
                const int shooterTeam = TeamOf(event.slot + 1);
                Vector3 target = player.Position();
                int targetGuest = -1, targetSoldier = -1;
                bool found = false;
                if (event.id == Net::kHostPlayer)
                {
                    found = TeamOf(0) != shooterTeam;
                }
                else if (event.id >= Net::kGuestPlayerBase)
                {
                    targetGuest = (int)(event.id - Net::kGuestPlayerBase);
                    if (targetGuest < Net::kMaxGuests && guests[targetGuest].active && TeamOf(targetGuest + 1) != shooterTeam)
                    {
                        target = guests[targetGuest].figure.position;
                        found = true;
                    }
                }
                else if ((targetSoldier = squad.FindById((uint16_t)event.id)) >= 0)
                {
                    const Soldier& soldier = squad.All()[(size_t)targetSoldier];
                    if (soldier.member >= 0 && SoldierTeam(soldier) != shooterTeam)
                    {
                        target = soldier.mover.position;
                        found = true;
                    }
                }
                if (!found) break;
                if (!share)
                {
                    // Зай, харагдах эсэх: зочны нүднээс байны цээж эсвэл толгой хүртэл хана, барилга байвал (хакердсан
                    // тоглоом хананы цаанаас, газрын зургийн нөгөө үзүүрээс "онох") хүлээж авахгүй. Сүлжээний хоцрогдлоор
                    // бай булангаас дөнгөж орсон байж болох тул цээж, толгой, хөлийн аль нэг нь харагдвал хангалттай.
                    const Vector3 eye = Vector3Add(peer.figure.position, { 0.0f, 1.5f, 0.0f });
                    // Хоцролтын нөхөлт: одоогийн ба сүүлийн 0.8 секундын байрлалууд (зочны дэлгэцэнд бай хоцорч харагдана)
                    std::vector<Vector3> candidates = { target };
                    for (const HistorySample& sample : hostHistory)
                    {
                        for (const auto& body : sample.bodies)
                        {
                            if (body.first == event.id) candidates.push_back(body.second);
                        }
                    }
                    bool inRange = false, visible = false;
                    for (const Vector3& at : candidates)
                    {
                        if (Vector3Distance(eye, at) > 360.0f) continue; // хамгийн холын буу (дурантай)-ны хүрэхээс хол
                        inRange = true;
                        visible = Vector3Distance(eye, at) < 3.0f;
                        for (const float height : { 1.2f, 1.65f, 0.3f })
                        {
                            if (visible) break;
                            const Vector3 point = Vector3Add(at, { 0.0f, height, 0.0f });
                            const float span = Vector3Distance(eye, point);
                            const Ray line = { eye, Vector3Scale(Vector3Subtract(point, eye), 1.0f / span) };
                            visible = world.RayDistance(line, span) >= span - 1.2f;
                        }
                        if (visible) break;
                    }
                    if (!inRange) break;
                    if (!visible)
                    {
                        TraceLog(LOG_WARNING, "COOP: rejected a guest hit on %u through a wall", (unsigned)event.id);
                        break;
                    }
                }
                if (options.screenshotPath) TraceLog(LOG_INFO, "HIT: guest %d -> human %u damage %.1f", event.slot, (unsigned)event.id, amount);
                if (event.id == Net::kHostPlayer) player.TakeDamage(share ? -amount * player.MaxHealth() : amount);
                else if (targetGuest >= 0) DamageGuest(targetGuest, amount);
                else if (squad.All()[(size_t)targetSoldier].alive)
                {
                    if (share) squad.DamageFraction(targetSoldier, std::min(1.0f, -amount), "зочны унаа");
                    else squad.Damage(targetSoldier, amount, "зочны сум");
                }
            }
            break;
        case Net::Msg::GuestTakeover:
            // Зочин: хост зөвшөөрлөө: AI гишүүний байранд (солих эсвэл унасан) — хостынхтой адил шилжилт
            if (coopGuest && (int)event.id < kTeamSize)
            {
                const int member = (int)event.id;
                const bool fell = !player.IsAlive();
                arsenals[activeMember] = arsenal;
                activeMember = member;
                arsenal = arsenals[member];
                player.Assume(event.position, player.Facing(), std::max(1.0f, event.amount), player.MaxHealth());
                player.SetLook(TeamMemberLook(member, progress.leaderSkin));
                player.SetHeld(HeldFor(arsenal.Current()));
                camera.Snap(event.position);
                aimToggled = false;
                guestSwitchTimer = 0.0f;
                if (fell) SetNotice("Та дараагийн дайчныхаа байранд орлоо", 2.5f);
                TraceLog(LOG_INFO, "COOP: guest now controls member %d (%.0f hp)", member, event.amount);
            }
            break;
        case Net::Msg::MissionLost:
            if (coopGuest)
            {
                TraceLog(LOG_INFO, "COOP: the host's team was defeated");
                LeaveCoop();
                if (state == GameState::Playing || state == GameState::Airstrike) ReturnToMap();
                OpenEndDialog("ХОСТЫН БАГ ЯЛАГДЛАА", "Хамтын тоглолт дууслаа: хостын баг бүгд унав.", false);
            }
            break;
        case Net::Msg::Ping:
            if (!battleActive)
            {
                if (!coopGuest)
                {
                    net.Except(event.slot);
                    net.SendPing((int)event.id, event.position, actor);
                }
                actorName = PlayerNameOf(actor);
                AddPing(event.position, (int)event.id, false);
            }
            break;
        case Net::Msg::BattleZone:
            if (coopGuest && battleActive)
            {
                const bool fresh = !shrinkZone.active;
                shrinkZone.active = true;
                shrinkZone.center = { event.position.x, event.position.z };
                shrinkZone.startRadius = std::clamp(event.position.y, ShrinkZone::kFinal, 1000.0f);
                if (fresh || std::fabs(shrinkZone.elapsed - event.amount) > 1.0f) shrinkZone.elapsed = std::max(0.0f, event.amount);
                if (fresh) TraceLog(LOG_INFO, "BATTLE: shrinking zone received, radius %.0f", shrinkZone.startRadius);
            }
            break;
        case Net::Msg::Ability:
            if (!battleActive)
            {
                if (!coopGuest)
                {
                    net.Except(event.slot);
                    net.SendAbility(event.province, event.position, event.id == 0xFFFF ? -1 : (int)event.id, actor);
                }
                actorName = PlayerNameOf(actor);
                ApplyAbility(event.province, event.position, event.id == 0xFFFF ? -1 : (int)event.id, false);
            }
            break;
        case Net::Msg::Stats:
        {
            OtherStats& other = otherStats[actor];
            other.stats.kills = (int)(event.id & 0xFFFF);
            other.stats.headshots = (int)(event.id >> 16);
            other.stats.revives = event.province & 0xFF;
            other.stats.downs = (event.province >> 8) & 0xFF;
            other.stats.accuracy = (event.province >> 16) & 0xFF;
            other.name = PlayerNameOf(actor);
            other.known = true;
            if (!coopGuest)
            {
                net.Except(event.slot);
                net.SendStats(other.stats.kills, other.stats.headshots, other.stats.revives, other.stats.downs, other.stats.accuracy, actor);
            }
            break;
        }
        case Net::Msg::Roster:
            if (coopGuest)
            {
                for (int i = 0; i < Net::kMaxGuests && i < (int)event.names.size(); ++i) rosterNames[i] = event.names[(size_t)i];
                ownSlot = std::clamp((int)event.id, 0, Net::kMaxGuests - 1);
                roomMode = (RoomMode)std::clamp(event.province, 0, 2);
                std::copy(std::begin(event.teams), std::end(event.teams), playerTeam);
            }
            break;
        case Net::Msg::MatchStart:
            if (coopGuest && state == GameState::Playing)
            {
                skirmish = battleActive = true;
                player.Heal(1.0e6f);
                if (player.IsAlive() && RideVehicle() < 0)
                {
                    player.Teleport(event.position);
                    camera.Snap(event.position);
                    world.Stream(event.position, true);
                }
                TraceLog(LOG_INFO, "STEP: skirmish_start guest team %d", OwnTeam());
                SetNotice("ТУЛААН ЭХЭЛЛЭЭ! Эсрэг талын дайчдыг ал", 4.0f);
            }
            break;
        case Net::Msg::MatchOver:
            if (coopGuest)
            {
                skirmish = battleActive = false;
                if (player.IsAlive()) player.Heal(1.0e6f);
                else guestRespawnTimer = kGuestRespawnTime;
                TraceLog(LOG_INFO, "STEP: skirmish_over winner %d, own team %d", (int)event.id, OwnTeam());
                ShowSkirmishResult((int)event.id);
            }
            break;
        case Net::Msg::Chat:
        {
            const std::string who = PlayerNameOf(actor);
            // Блоклосон тоглогчийн мессеж харагдахгүй (хост бусад зочдод дамжуулсаар); муу үгийг шүүнэ (ChatFilter.h)
            if (!ChatMuted(who))
            {
                AddChatLine((who.empty() ? std::string("Найз") : who) + ": " + FilterChat(event.text), false, who);
            }
            if (!coopGuest)
            {
                net.Except(event.slot);
                net.SendChat(event.text, actor);
            }
            Audio::Play(Sfx::Marker, player.Position(), 0.5f, 1.4f);
            break;
        }
        case Net::Msg::StageSync:
            // Зочин: өрөөний ахиц (журнал, газрын зургийн тэмдэглэгээ хосттой ижил)
            if (coopGuest)
            {
                StageSave stage;
                if (ParseStageText(event.text, stage))
                {
                    if (stage.done != guestStage.done) TraceLog(LOG_INFO, "COOP: room progress %u from host", stage.done);
                    mission.SyncFrom(stage);
                }
            }
            break;
        case Net::Msg::GuestSwitch:
            // Хост: зочин өөрийн AI гишүүн рүү шилжих хүсэлт
            if (!coopGuest && peer.active && peer.figure.alive)
            {
                const std::vector<Soldier>& soldiers = squad.All();
                for (size_t i = 0; i < soldiers.size(); ++i)
                {
                    if (soldiers[i].guestOwner == event.slot && soldiers[i].alive && soldiers[i].member == (int)event.id)
                    {
                        GuestTakeOver(event.slot, (int)i, false, event.accepted);
                        break;
                    }
                }
            }
            break;
        case Net::Msg::GuestRecruit:
            // Хост: зочны элсүүлсэн цэрэг: зочны дэргэд гарч, зочныг дагаж зомбитой байлдана. Зочин дэлгүүрт (хостын
            // дэлгэц дээр) байгаа үед, нэг нэгээр, зочны багт 8-аас ихгүй (хуурамчаар олноор нэмэхээс).
            if (!coopGuest && peer.active && peer.recruitCooldown <= 0.0f &&
                world.InSafeRoom(peer.figure.position.x, peer.figure.position.z))
            {
                int recruits = 0;
                for (const Soldier& soldier : squad.All()) recruits += soldier.alive && soldier.guestOwner == event.slot && soldier.member < 0 ? 1 : 0;
                peer.recruitCooldown = 0.4f;
                for (int k = 0; k < std::min((int)event.id, std::max(0, std::min(1, 8 - recruits))); ++k)
                {
                    const float angle = (float)(squad.Total() % 8) * 0.785f;
                    Vector3 spot = { peer.figure.position.x + std::sin(angle) * 2.5f, 0.0f,
                                     peer.figure.position.z + std::cos(angle) * 2.5f };
                    world.ResolveHorizontal(spot, 0.4f, 1.8f, 0.0f);
                    spot.y = world.GroundHeight(spot.x, spot.z);
                    squad.Add(spot, peer.figure.facing);
                    squad.All().back().guestTeam = true;
                    squad.All().back().guestOwner = (int8_t)event.slot;
                }
            }
            break;
        case Net::Msg::GuestInteract:
            // Хост: зочин даалгаврын объектод E дарав. Биелвэл зочид шууд мэдэнэ (2 секунд хүлээхгүй).
            if (!coopGuest && !battleActive && peer.active && peer.figure.alive && !(peer.figure.flags & (Net::kDowned | Net::kRiding)) &&
                mission.PartnerInteract((int)(event.id & 255u), (int)(event.id >> 8), peer.figure.position, squad, event.slot))
            {
                stageSyncTimer = 0.0f;
            }
            break;
        case Net::Msg::GuestHeal:
            // Дэлгүүрт байгаа үед, 5 секундэд нэг удаа
            if (!coopGuest && peer.healCooldown <= 0.0f && world.InSafeRoom(peer.figure.position.x, peer.figure.position.z))
            {
                peer.healCooldown = 5.0f;
                peer.ResetHealthCheck();
                for (Soldier& soldier : squad.All())
                {
                    if (soldier.guestOwner == event.slot && soldier.alive) soldier.health = soldier.maxHealth;
                }
            }
            break;
        case Net::Msg::GuestSetup:
            // Хост: зочны гишүүдийн амь (Gold-ийн сайжруулалт), Gold-оор авсан цэргүүд
            if (!coopGuest && !peer.setup.pending)
            {
                // Серверээс зочны жинхэнэ цэрэг, амийн түвшин ирэхийг хүлээнэ (ApplyGuestSetup, UpdateCoopMission)
                peer.setup.pending = true;
                peer.setup.health = event.amount;
                peer.setup.soldiers = (int)event.id;
                peer.setup.waited = 0.0f;
            }
            break;
        case Net::Msg::BattleOver:
            // Зочин: хост тулааны үр дүнг тооцлоо; серверт өөрөө мэдэгдэж баталгаажуулна
            if (coopGuest && battleActive)
            {
                // Хостын мэдэгдлийг шууд давтахгүй: өөрийн дэлгэц дээрх байдлаар шалгаж серверт мэдэгдэнэ (зөрвөл хүчингүй)
                // (2: тэнцээ: хоёр баг зэрэг унасан — өөрийн дэлгэц дээр ч тэгвэл серверт "шийдэгдээгүй")
                const bool won = event.id == 1, draw = event.id == 2;
                TraceLog(LOG_INFO, "BATTLE: host says guest %s", draw ? "drew" : won ? "won" : "lost");
                TraceLog(LOG_INFO, "STEP: result host says guest %s", draw ? "drew" : won ? "won" : "lost");
                verdictPending = true;
                verdictHostSaysGuest = won;
                verdictTimer = 0.0f;
                battleActive = false;
                SetNotice(draw ? "ТЭНЦЭЭ: хоёр баг зэрэг унав" : won ? "ТУЛААНД ЯЛЛАА! Хост болж байна..." : "ТУЛААНД ЯЛАГДЛАА", 4.0f);
            }
            break;
        case Net::Msg::KillReward:
            if (coopGuest)
            {
                progress.coins += (int)event.amount;
                progress.kills += 1;
                missionKills += 1;
                coinPopups.push_back({ event.position, (int)event.amount, 0.0f });
            }
            break;
        case Net::Msg::BarrelExploded:
            if (coopGuest) barrels.Trigger((int)event.id);
            break;
        case Net::Msg::MissionWon:
            if (coopGuest && (state == GameState::Playing || state == GameState::Airstrike))
            {
                airstrike.Stop();
                // Зочин зөвхөн хостод тусална: аймаг зочны хадгалалтад чөлөөлөгдөхгүй, шагнал авахгүй (устгасан
                // зомбины зоос л үлдэнэ). Өөрөө тоглох бол аймгийг өөрийн эрхээр нээнэ.
                lastReward = 0;
                helpedHost = true;
                myStats.kills = missionKills;
                SendMyStats();
                Save();
                state = GameState::Won;
                // Хамт тоглолт: өрөөнөөс гарсан гэж мэдэгдэхгүй (хост дуусгахад сервер бүгдэд шагнал өгч өрөөг хаана)
                const bool coop = Account::RoomCoop();
                if (coop) SetNotice(TextFormat("ХАМТ ДАВЛАА! Хүн бүр +%d Gold", Account::CoopReward()), 5.0f);
                LeaveCoop(!coop);
            }
            break;

        case Net::Msg::Leave:
            if (coopGuest && battleActive && !skirmish)
            {
                // Тулааны үеэр хост гарсан (тасарсан): энэ төхөөрөмж ертөнцийг үргэлжлүүлж хостын багийг AI тулалдуулна
                TakeOverBattle();
            }
            else if (coopGuest && (verdictPending || Account::BattlePending()))
            {
                // Тулаан дууссан, сервер үр дүнг шийдэж байна (ялагдсан хост гарлаа): хүлээнэ. Ялсан бол эндээс хост
                // болж үргэлжлүүлнэ (MigrateToHost), ялагдсан, хүчингүй бол UpdateBattle газрын зураг руу буцаана.
                TraceLog(LOG_INFO, "COOP: the host left after the battle, waiting for the server result");
                hostGone = true;
                SetNotice("Тулаан дууслаа — үр дүнг баталгаажуулж байна...", 4.0f);
            }
            else if (coopGuest)
            {
                LeaveCoop();
                coopStatus = "Хост тоглолтоос гарлаа";
                if (state == GameState::Playing) ReturnToMap();
                OpenEndDialog("ХАМТЫН ТОГЛОЛТ ДУУСЛАА", "Хост тоглолтоос гарлаа.", false);
            }
            else if (net.GetRole() == Net::Role::Host)
            {
                if (battleActive && !skirmish) guestWasAbsent = true; // (үр дүнг "зочин тасарсан" гэж мэдэгдэнэ)
                TraceLog(LOG_INFO, "STEP: opponent_left guest %s is gone (battle %d)", peer.name.c_str(), (int)battleActive);
                if (battleActive && !skirmish && peer.active && peer.figure.alive)
                {
                    // Тулааны үеэр зочин гарсан (тасарсан): түүний дүр 1 минут хөдлөхгүй, дараа нь AI тулалдана
                    squad.AddGuestFighter(event.slot, peer.figure.member, peer.figure.position, peer.figure.facing,
                                          std::max(1.0f, peer.health), 60.0f);
                    SetNotice(peer.name + " тасарлаа — 1 минутын дараа түүний багийг AI удирдана", 4.0f);
                }
                else
                {
                    SetNotice(peer.name + " тоглолтоос гарлаа", 2.5f);
                }
                recentGuests.push_back({ peer.name, peer.player, GetTime() }); // (буцаж ирвэл асуулгүй хүлээн авна)
                ResetGuest(event.slot);
                rosterDirty = true;
            }
            else if (waitingForReply)
            {
                TraceLog(LOG_INFO, "STEP: join_failed disconnected: %s", event.text.empty() ? "connection closed" : event.text.c_str());
                LeaveCoop();
                coopStatus = event.text.empty() ? "Холбогдож чадсангүй" : event.text;
            }
            break;
        default:
            break;
        }
    }
}

// ---------------------------------------------------------------- Тулаан (нээлттэй өрөө)

void Game::ResetGuest(int slot)
{
    GuestPeer& peer = guests[slot];
    if (peer.vehicle >= 0) garage.ClearRemote(peer.vehicle); // зочин гарсан: унаа зогсож үлдэнэ
    horde.SetRemoteTarget(slot, false, {});
    // (тулаан: баг нь үлдэж, тэр зочин буцаж ирж болно)
    const bool teamSpawned = peer.teamSpawned;
    const std::string teamOwner = peer.teamOwner;
    const int teamOwnerPlayer = peer.teamOwnerPlayer;
    const float memberHealth = peer.memberHealth;
    peer = GuestPeer{};
    peer.teamSpawned = teamSpawned;
    peer.teamOwner = teamOwner;
    peer.teamOwnerPlayer = teamOwnerPlayer;
    peer.memberHealth = memberHealth;
}

void Game::SetDuelTeams()
{
    playerTeam[0] = 0;
    for (int who = 1; who <= Net::kMaxGuests; ++who) playerTeam[who] = 1;
}

void Game::AddToRoomTeams(int who)
{
    if (roomMode == RoomMode::Coop) playerTeam[who] = 0;
    else if (roomMode == RoomMode::Free) playerTeam[who] = (uint8_t)who;
    else
    {
        // Цөөн хүнтэй баг руу
        int counts[2] = { 1 - playerTeam[0], playerTeam[0] };
        for (int i = 0; i < Net::kMaxGuests; ++i)
        {
            if (i + 1 != who && guests[i].joined) ++counts[playerTeam[i + 1] & 1];
        }
        playerTeam[who] = counts[1] < counts[0] ? 1 : 0;
    }
}

void Game::SetRoomMode(RoomMode mode)
{
    roomMode = mode;
    if (mode == RoomMode::Teams)
    {
        playerTeam[0] = 0;
        for (int i = 0; i < Net::kMaxGuests; ++i)
        {
            playerTeam[i + 1] = 0;
            if (guests[i].joined) AddToRoomTeams(i + 1);
        }
    }
    else
    {
        for (int who = 0; who <= Net::kMaxGuests; ++who) playerTeam[who] = mode == RoomMode::Free ? (uint8_t)who : (uint8_t)0;
    }
    rosterDirty = true;
}

bool Game::SkirmishWaiting() const
{
    // Тулааны мэдэгдлийг ирсэн зочдод л илгээдэг: ачаалж буй зочин, хариу хүлээж буй хүсэлт байвал эхлэхгүй
    if (joinRequestPending || !pendingJoins.empty()) return true;
    for (const GuestPeer& peer : guests)
    {
        if (peer.joined && !peer.active) return true;
    }
    return false;
}

bool Game::SkirmishReady() const
{
    if (roomMode == RoomMode::Coop || coopGuest || SkirmishWaiting()) return false;
    for (int i = 0; i < Net::kMaxGuests; ++i)
    {
        if (guests[i].active && TeamOf(i + 1) != TeamOf(0)) return true;
    }
    for (int i = 0; i < Net::kMaxGuests; ++i)
    {
        for (int j = i + 1; j < Net::kMaxGuests; ++j)
        {
            if (guests[i].active && guests[j].active && TeamOf(i + 1) != TeamOf(j + 1)) return true;
        }
    }
    return false;
}

void Game::StartSkirmish()
{
    if (!SkirmishReady() || battleActive) return;
    if (joinRequestPending)
    {
        net.AnswerJoin(pendingSlot, false, provinceIndex);
        joinRequestPending = false;
    }
    for (const PendingJoin& join : pendingJoins) net.AnswerJoin(join.slot, false, provinceIndex);
    pendingJoins.clear();
    skirmish = battleActive = true;
    battleDrawTimer = 0.0f;
    takeoverCooldown = 3.0f;
    SendRoster(); // (багууд гарах байрлалаас өмнө хүрнэ)
    rosterDirty = false;
    // Баг бүр тойргийн өөр өөр талд: хосттой ойр байрласан бүх хүн багтайгаа цугларна
    const Vector3 center = player.Position();
    std::vector<int> teams;
    auto teamIndex = [&](int team) {
        const auto found = std::find(teams.begin(), teams.end(), team);
        if (found != teams.end()) return (int)(found - teams.begin());
        teams.push_back(team);
        return (int)teams.size() - 1;
    };
    teamIndex(TeamOf(0));
    for (int i = 0; i < Net::kMaxGuests; ++i)
    {
        if (guests[i].active) teamIndex(TeamOf(i + 1));
    }
    const float start = (float)GetRandomValue(0, 359) * DEG2RAD;
    int placed[Net::kMaxGuests + 1] = {};
    auto spawnFor = [&](int team) {
        const int index = teamIndex(team);
        const float angle = start + (float)index * (2.0f * PI / (float)teams.size());
        Vector3 spot = center;
        for (float distance = 120.0f; distance >= 30.0f; distance -= 15.0f)
        {
            const float x = center.x + std::sin(angle) * distance, z = center.z + std::cos(angle) * distance;
            if (!world.InsideBoundary(x, z) || world.InteriorAt(x, z) >= 0) continue;
            spot = { x, 0.0f, z };
            break;
        }
        // Нэг багийнхан зэрэгцэж
        const int rank = placed[index]++;
        spot.x += (float)(rank % 3) * 4.0f;
        spot.z += (float)(rank / 3) * 4.0f;
        world.ResolveHorizontal(spot, config.playerRadius, config.playerHeight, 0.0f);
        spot.y = world.GroundHeight(spot.x, spot.z);
        return spot;
    };
    squad.ReviveFighters();
    if (player.IsAlive()) player.Heal(1.0e6f);
    else player.Reset(player.MaxHealth());
    if (RideVehicle() < 0)
    {
        const Vector3 spot = spawnFor(TeamOf(0));
        player.Teleport(spot);
        camera.Snap(spot);
        world.Stream(spot, true);
    }
    for (int i = 0; i < Net::kMaxGuests; ++i)
    {
        if (!guests[i].active) continue;
        guests[i].teamSpawned = true; // унасан дайчид дахин үүсэхгүй
        guests[i].ResetHealthCheck();
        guests[i].forcedDown = false;
        net.To(i);
        net.SendMatchStart(spawnFor(TeamOf(i + 1)));
    }
    for (Soldier& soldier : squad.All())
    {
        if (soldier.member < 0 || soldier.riding >= 0) continue;
        Vector3 spot = spawnFor(SoldierTeam(soldier));
        soldier.mover.position = spot;
        soldier.path.clear();
        soldier.holding = false;
    }
    roomPanelOpen = false;
    LockCursor();
    TraceLog(LOG_INFO, "STEP: skirmish_start mode %d, %d teams", (int)roomMode, (int)teams.size());
    SetNotice("ТУЛААН ЭХЭЛЛЭЭ! Эсрэг талын дайчдыг ал", 4.0f);
}

void Game::ShowSkirmishResult(int winner)
{
    std::string text;
    if (winner == 255) text = "ТЭНЦЭЭ: бүгд зэрэг унав";
    else if (winner == OwnTeam()) text = "ТА ЯЛЛАА!";
    else if (roomMode == RoomMode::Free)
    {
        const std::string name = winner == 0 && coopGuest ? hostName : PlayerNameOf(winner);
        text = (name.empty() ? std::string("Өрсөлдөгч") : name) + " ЯЛЛАА";
    }
    else text = "ТАНАЙ БАГ ЯЛАГДЛАА";
    SetNotice(text + " — хамтын тоглолт үргэлжилнэ", 5.0f);
    PushFeed(text, winner == OwnTeam() ? Color{ 120, 225, 120, 255 } : Color{ 255, 170, 70, 255 });
}

void Game::EndSkirmish(int winner)
{
    net.SendMatchOver(winner);
    skirmish = battleActive = false;
    battleDrawTimer = 0.0f;
    squad.ReviveFighters();
    if (player.IsAlive()) player.Heal(1.0e6f);
    else
    {
        player.Reset(player.MaxHealth());
        camera.Snap(player.Position());
    }
    for (GuestPeer& peer : guests)
    {
        peer.ResetHealthCheck();
        peer.forcedDown = false;
        peer.teamSpawned = false;
    }
    TraceLog(LOG_INFO, "STEP: skirmish_over winner %d, own team %d", winner, OwnTeam());
    ShowSkirmishResult(winner);
}

void Game::UpdateSkirmishResult(float dt)
{
    if (battleGrace > 0.0f) return;
    int standing = 0, last = 255;
    for (int team = 0; team <= Net::kMaxGuests; ++team)
    {
        if (TeamStanding(team) > 0)
        {
            ++standing;
            last = team;
        }
    }
    battleDrawTimer = standing == 0 ? battleDrawTimer + dt : 0.0f;
    if (takeoverCooldown > 0.0f) return;
    if (standing == 1) EndSkirmish(last);
    else if (battleDrawTimer > 3.0f) EndSkirmish(255);
}

Rectangle Game::RoomChipRect() const
{
    return { (float)ViewWidth() * 0.5f - 62.0f, 88.0f, 124.0f, 30.0f };
}

bool Game::RoomPanelAllowed() const
{
    if (state != GameState::Playing || !net.Connected() || (battleActive && !skirmish)) return false;
    // Gold-той өрөөнд тулааны зочин орж ирнэ; найзтай бол сервер тулааны зочин оруулахгүй
    return coopGuest || !(Account::CurrentRoomRole() == Account::RoomRole::Host && Account::RoomPvp() && !Account::RoomCoop());
}

namespace
{
    constexpr float kRoomPanelW = 620.0f, kRoomRowH = 38.0f;
    Rectangle RoomPanelArea(int width, int height)
    {
        const float h = 124.0f + kRoomRowH * 6.0f + 66.0f;
        return { ((float)width - kRoomPanelW) * 0.5f, std::max(8.0f, ((float)height - h) * 0.5f), kRoomPanelW, h };
    }
    Rectangle RoomModeRect(Rectangle panel, int mode)
    {
        const float w = (panel.width - 48.0f - 16.0f) / 3.0f;
        return { panel.x + 24.0f + (float)mode * (w + 8.0f), panel.y + 62.0f, w, 42.0f };
    }
    Rectangle RoomRowRect(Rectangle panel, int who)
    {
        return { panel.x + 24.0f, panel.y + 118.0f + (float)who * kRoomRowH, panel.width - 48.0f, kRoomRowH - 4.0f };
    }
    Rectangle RoomStartRect(Rectangle panel)
    {
        return { panel.x + panel.width * 0.5f - 170.0f, panel.y + panel.height - 58.0f, 340.0f, 46.0f };
    }
}

void Game::UpdateRoomPanel()
{
    if (!InMousePressed(MOUSE_BUTTON_LEFT)) return;
    const Vector2 pointer = InPointer();
    const Rectangle panel = RoomPanelArea(ViewWidth(), ViewHeight());
    if (coopGuest || !CheckCollisionPointRec(pointer, panel)) // (зочин горим өөрчлөхгүй: хаа ч дарвал хаагдана)
    {
        roomPanelOpen = false;
        LockCursor();
        return;
    }
    if (skirmish)
    {
        if (CheckCollisionPointRec(pointer, RoomStartRect(panel))) EndSkirmish(255);
        return;
    }
    for (int mode = 0; mode < 3; ++mode)
    {
        if (CheckCollisionPointRec(pointer, RoomModeRect(panel, mode)) && (RoomMode)mode != roomMode) SetRoomMode((RoomMode)mode);
    }
    if (roomMode == RoomMode::Teams)
    {
        // Багийн мөр дээр дарвал нөгөө баг руу шилжинэ
        for (int who = 0; who <= Net::kMaxGuests; ++who)
        {
            const bool present = who == 0 || guests[who - 1].joined;
            if (present && CheckCollisionPointRec(pointer, RoomRowRect(panel, who)))
            {
                playerTeam[who] = playerTeam[who] == 0 ? 1 : 0;
                rosterDirty = true;
            }
        }
    }
    if (CheckCollisionPointRec(pointer, RoomStartRect(panel))) StartSkirmish();
}

void Game::DrawRoomPanel() const
{
    const Rectangle panel = RoomPanelArea(ViewWidth(), ViewHeight());
    Ui::PanelAccent(panel, Ui::kInfo, { 16, 24, 36, 245 });
    Ui::TextDisplay("ӨРӨӨ", (int)panel.x + 24, (int)panel.y + 16, 26, Ui::kText, 0.06f);
    if (!InTouchMode()) Ui::Text("L — хаах", (int)(panel.x + panel.width) - 92, (int)panel.y + 24, 15, Ui::kTextDim);
    const Vector2 pointer = InPointer();
    static const char* const modes[] = { "ХАМТРАН ТОГЛОХ", "БАГ БАГААРАА", "ХҮН БҮР ӨӨРӨӨ" };
    for (int mode = 0; mode < 3; ++mode)
    {
        const Rectangle area = RoomModeRect(panel, mode);
        const bool chosen = (int)roomMode == mode;
        Ui::Button(area, modes[mode], chosen ? Ui::ButtonKind::Primary : Ui::ButtonKind::Secondary,
                   !coopGuest && !skirmish && CheckCollisionPointRec(pointer, area), 15);
    }
    const Color teamColors[2] = { { 90, 170, 255, 255 }, { 255, 120, 90, 255 } };
    for (int who = 0; who <= Net::kMaxGuests; ++who)
    {
        const Rectangle row = RoomRowRect(panel, who);
        std::string name;
        if (who == 0) name = coopGuest ? hostName : PlayerName();
        else name = coopGuest ? rosterNames[who - 1] : guests[who - 1].name;
        const bool own = coopGuest ? who == ownSlot + 1 : who == 0;
        Ui::Fill(row, Fade(WHITE, name.empty() ? 0.03f : 0.07f));
        if (name.empty())
        {
            Ui::Text("(сул байр)", (int)row.x + 12, (int)row.y + 8, 15, Ui::kTextDim);
            continue;
        }
        Ui::TextBold(name.c_str(), (int)row.x + 12, (int)row.y + 7, 17, own ? Ui::kAccent : Ui::kText);
        if (who == 0) Ui::Text("хост", (int)row.x + 20 + Ui::MeasureBold(name.c_str(), 17), (int)row.y + 9, 14, Ui::kTextDim);
        const char* tag = roomMode == RoomMode::Teams ? (TeamOf(who) == 0 ? "ХӨХ БАГ" : "УЛААН БАГ")
                        : roomMode == RoomMode::Free  ? "ГАНЦААРАА" : "ХАМТ";
        const Color color = roomMode == RoomMode::Teams ? teamColors[TeamOf(who) & 1] : Ui::kTextDim;
        Ui::TextBold(tag, (int)(row.x + row.width) - 12 - Ui::MeasureBold(tag, 15), (int)row.y + 9, 15, color);
    }
    const Rectangle start = RoomStartRect(panel);
    if (coopGuest)
    {
        const char* text = skirmish ? "Тулаан явагдаж байна" : "Хост горимоо сонгож, тулаан эхлүүлнэ";
        Ui::Text(text, (int)(start.x + start.width * 0.5f) - Ui::Measure(text, 16) / 2, (int)start.y + 14, 16, Ui::kTextDim);
    }
    else if (skirmish)
    {
        Ui::Button(start, "ТУЛААНЫГ ЗОГСООХ", Ui::ButtonKind::Danger, CheckCollisionPointRec(pointer, start), 18);
    }
    else if (roomMode == RoomMode::Coop)
    {
        const char* text = "Тулаан хийх бол дээрээс горим сонгоно уу";
        Ui::Text(text, (int)(start.x + start.width * 0.5f) - Ui::Measure(text, 16) / 2, (int)start.y + 14, 16, Ui::kTextDim);
    }
    else if (SkirmishReady())
    {
        Ui::Button(start, "ТУЛААН ЭХЛҮҮЛЭХ", Ui::ButtonKind::Primary, CheckCollisionPointRec(pointer, start), 18);
    }
    else
    {
        const char* text = SkirmishWaiting() ? "Тоглогч нэгдэж байна, түр хүлээнэ үү" : "Эсрэг талд хамгийн багадаа нэг тоглогч хэрэгтэй";
        Ui::Text(text, (int)(start.x + start.width * 0.5f) - Ui::Measure(text, 16) / 2, (int)start.y + 14, 16, Ui::kTextDim);
    }
}

void Game::DrawAllyTags() const
{
    // Найзуудын тулаан: нэг багийнхны нэр толгой дээр нь (дайснаас ялгана); тулаангүй үед цонх нээх товч (утас)
    if (InTouchMode() && state == GameState::Playing && !battleActive && !roomPanelOpen && RoomPanelAllowed())
    {
        const Rectangle chip = RoomChipRect();
        Ui::Fill(chip, Fade({ 12, 18, 28, 255 }, 0.78f));
        const char* text = "ӨРӨӨ";
        Ui::TextBold(text, (int)(chip.x + chip.width * 0.5f) - Ui::MeasureBold(text, 16) / 2, (int)chip.y + 6, 16, Ui::kInfo);
    }
    if (!skirmish) return;
    const Camera3D& view = camera.Get();
    ForEachOtherPlayer([&](const RemoteFigure& figure, const std::string& name, int who) {
        if (IsEnemy(who) || !figure.alive || name.empty()) return;
        const Vector3 head = { figure.position.x, figure.position.y + 2.1f, figure.position.z };
        if (Vector3DotProduct(Vector3Subtract(head, view.position), Vector3Subtract(view.target, view.position)) <= 0.0f) return;
        const Vector2 at = GetWorldToScreenEx(head, view, ViewWidth(), ViewHeight());
        Ui::TextShadow(name.c_str(), (int)at.x - Ui::Measure(name.c_str(), 15) / 2, (int)at.y, 15, { 120, 225, 120, 255 });
    });
}

void Game::ResetGuests()
{
    for (int i = 0; i < Net::kMaxGuests; ++i) ResetGuest(i);
    roomMode = RoomMode::Coop;
    skirmish = false;
    roomPanelOpen = false;
    std::fill(std::begin(playerTeam), std::end(playerTeam), (uint8_t)0);
    joinRequestPending = false;
    pendingJoins.clear();
    recentGuests.clear();
    guestSlot = 0;
}

bool Game::GuestNear(Vector3 position, float distance) const
{
    for (const GuestPeer& peer : guests)
    {
        if (peer.active && peer.figure.alive && HorizontalDistance(peer.figure.position, position) < distance) return true;
    }
    return false;
}

bool Game::BattleRoom(bool coop) const
{
    return (Account::CurrentRoomRole() == Account::RoomRole::Host && !coop) || options.battleTest;
}

bool Game::CanTakeGuest(int slot, bool coop) const
{
    if (skirmish) return false; // найзуудын тулаан дуустал
    if (!battleActive && !BattleRoom(coop)) return true; // хамтын тоглолт: өрөө дүүртэл (Net)
    // Тулаан: нэг өрсөлдөгч (ялагдсан нь гарч амжаагүй байж болно)
    if (joinRequestPending && pendingSlot != slot) return false;
    const GuestPeer& rival = BattleGuest();
    if (guestDefeated) return true;
    return !rival.active && !(rival.joined && guestSlot != slot && net.SlotConnected(guestSlot));
}

bool Game::IsGuestReturning(int index, int slot, const std::string& name) const
{
    const GuestPeer& peer = guests[index];
    const int player = net.SlotPlayer(slot);
    if (!peer.joined || !SamePlayer(peer.name, peer.player, name, player)) return false;
    // Данс мэдэгдэхгүй үед холбоотой өөр зочинтой ижил нэртэй бол өөр хүн (тэр зочныг хөөхгүй)
    return (peer.player >= 0 && player >= 0) || index == slot || !net.SlotConnected(index);
}

bool Game::ReturningGuest(int slot, const std::string& name) const
{
    for (int i = 0; i < Net::kMaxGuests; ++i)
    {
        if (IsGuestReturning(i, slot, name)) return true;
    }
    const int player = net.SlotPlayer(slot);
    for (const RecentGuest& entry : recentGuests)
    {
        if (SamePlayer(entry.name, entry.player, name, player) && GetTime() - entry.leftAt < 10.0 * 60.0) return true;
    }
    return false;
}

void Game::PumpJoinQueue()
{
    if (joinRequestPending || pendingJoins.empty()) return;
    const PendingJoin next = pendingJoins.front();
    pendingJoins.erase(pendingJoins.begin());
    joinRequestPending = true;
    pendingSlot = next.slot;
    joinRequester = next.name;
    joinCoop = next.coop;
    // Нээлттэй өрөө: асуулгүй шууд (газрын зураг, журнал, дэлгүүр, цэс нээлттэй байсан ч)
    // (найзын кодоор орсон бол хост Y / ✓ дарж зөвшөөрнө: код таасан танихгүй хүн шууд орохгүй)
    if ((Account::CurrentRoomRole() == Account::RoomRole::Host && !joinCoop) || (options.screenshotPath && options.coopTest))
    {
        AcceptGuest();
    }
}

void Game::SendRoster()
{
    std::vector<std::string> names;
    for (const GuestPeer& peer : guests) names.push_back(peer.name);
    for (int i = 0; i < Net::kMaxGuests; ++i)
    {
        if (!net.SlotConnected(i)) continue;
        net.To(i);
        net.SendRoster(names, i, (int)roomMode, playerTeam);
    }
}

std::string Game::PlayerNameOf(int who) const
{
    if (coopGuest) return who == 0 ? hostName : rosterNames[who - 1];
    return who > 0 ? guests[who - 1].name : std::string();
}

void Game::DamageGuest(int slot, float amount)
{
    // Сөрөг: амийн дээд хэмжээний хувь (унаагаар дайрсан)
    net.To(slot);
    net.SendGuestDamage(amount);
    GuestPeer& peer = guests[slot];
    if (battleActive && peer.shadow >= 0.0f)
    {
        // Зочны тоглоомтой ижил томьёо (Player::TakeDamage): багийн бат бөхөд хуваана; 0 хүрвэл "унасан" (1 амьтай)
        peer.shadow -= (amount < 0.0f ? -amount * peer.memberHealth : amount) / kTeamToughness;
        peer.shadow = std::max(peer.shadow, 1.0f);
    }
}

float Game::WallDt()
{
    // Бодит цаг (кадрын dt нь 1/30 с-ээр хязгаарлагдсан тул удаан төхөөрөмж дээр тоглоомын цаг удааширдаг): сервертэй
    // уялдсан хугацаанд. Түр зогсолт, ачааллын урт кадрыг 1 с-ээр хязгаарлана.
    return std::min(GetFrameTime(), 1.0f);
}

float Game::GuestHumanDamageCap(int slot) const
{
    // Зочны хамгийн хүчтэй зэвсгийн нэг сум, толгойд (серверийн мэдэх хохирлын түвшин, зэргээр). Мэдэхгүй бол хуучин
    // ерөнхий хязгаар (2100: дурантай буу, дээд түвшин, толгойд). 5% сүлжээний бөөрөнхийлөлтийн зөрүү.
    const int who = net.SlotPlayer(slot);
    const int level = Account::RoomGuestDamageLevel(who), rank = Account::RoomGuestRank(who);
    if (level < 0 || rank <= 0) return 2100.0f;
    return std::min(2100.0f, WeaponMaxDamage(level) * RankBonus(rank) * HitZoneMultiplier(HitZone::Head) * 1.05f);
}

bool Game::AllowGuestHit(int slot, float& amount, float cap)
{
    // Хамгийн хурдан зэвсгийн давтамжаас (үрлэн буу 8 үрэл, автомат ~10/с) их бол хуурамч мэдэгдэл
    float& tokens = guests[slot].hitTokens;
    if (tokens < 1.0f) return false;
    tokens -= 1.0f;
    if (!(amount == amount)) return false; // NaN
    amount = std::clamp(amount, -cap, cap);
    return true;
}

void Game::ApplyGuestSetup(int slot)
{
    GuestPeer& peer = guests[slot];
    // Зочны мэдэгдсэн амь, Gold-ийн цэргийг серверийн мэдээгээр хязгаарлана (тоглоомоо өөрчилж нэмэхээс)
    const int who = net.SlotPlayer(slot);
    const int serverSoldiers = Account::RoomGuestSoldiers(who), serverLevel = Account::RoomGuestHealthLevel(who);
    const int guestRank = Account::RoomGuestRank(who);
    const float maxHealth = (config.playerBaseHealth +
                             kHealthPerLevel * (float)(serverLevel >= 0 ? serverLevel : ShopMaxLevel(ShopItem::Health))) *
                            RankBonus(guestRank > 0 ? guestRank : 1);
    peer.memberHealth = std::clamp(peer.setup.health, 50.0f, maxHealth);
    for (Soldier& soldier : squad.All())
    {
        if (soldier.guestOwner == slot && soldier.member >= 0) soldier.health = soldier.maxHealth = peer.memberHealth;
    }
    int soldiers = std::clamp(peer.setup.soldiers, 0, kMaxSoldiers);
    if (serverSoldiers >= 0) soldiers = std::min(soldiers, serverSoldiers);
    if (peer.keepRecruits) soldiers = 0; // (дахин нэгдсэн зочин: түүний цэргүүд өрөөнд хэвээр байгаа)
    peer.keepRecruits = false;
    for (int k = 0; k < soldiers; ++k)
    {
        const float angle = (float)k * 1.3f;
        Vector3 spot = { peer.figure.position.x + std::sin(angle) * 3.0f, 0.0f, peer.figure.position.z + std::cos(angle) * 3.0f };
        world.ResolveHorizontal(spot, 0.4f, 1.8f, 0.0f);
        spot.y = world.GroundHeight(spot.x, spot.z);
        squad.Add(spot, peer.figure.facing);
        squad.All().back().guestTeam = true;
        squad.All().back().guestOwner = (int8_t)slot;
        squad.All().back().bought = true; // үхвэл зочинд SoldierLost
    }
    peer.setup = PendingGuestSetup{};
}

int Game::GuestViewVerdict() const
{
    // Зочны дэлгэц дээрх байдал: хостын баг (хост + түүний 2 дайчин), зочны баг (өөрөө + 2 дайчин, хост тооцдог)
    // Хосттой ижил: зөвхөн босоо дайчид тоологдоно. Унасан (босгохыг хүлээж буй) дайчин тооцогдохгүй: хост өөрөө үхэж,
    // үлдсэн нь унасан бол "хостын баг унав" гэдэг (SwitchMember унасан гишүүн рүү шилжихгүй).
    int hostAlive = (guestView.host.flags & Net::kAlive) && !(guestView.host.flags & Net::kDowned) ? 1 : 0;
    int guestAlive = player.IsAlive() && !player.IsDowned() ? 1 : 0;
    for (const Net::SoldierState& soldier : guestView.soldiers)
    {
        if (soldier.alive != 1 || soldier.member < 0) continue;
        if (soldier.guest) ++guestAlive;
        else ++hostAlive;
    }
    if (hostAlive == 0 && guestAlive > 0) return 1;
    if (guestAlive == 0 && hostAlive > 0) return 0;
    return -1;
}

int Game::TeamStanding(int team) const
{
    // Үндсэн дайчид: тоглогчид + тэдний багийн гишүүд (элсүүлсэн цэрэг тооцогдохгүй)
    // Унасан хүн тооцогдохгүй: зочны тоглоомын шалгалттай (GuestViewVerdict) ижил дүрэм
    int alive = 0;
    if (TeamOf(0) == team && player.IsAlive() && !player.IsDowned()) ++alive;
    for (int i = 0; i < Net::kMaxGuests; ++i)
    {
        const GuestPeer& peer = guests[i];
        if (peer.active && TeamOf(i + 1) == team && peer.figure.alive && !(peer.figure.flags & Net::kDowned) && !peer.forcedDown) ++alive;
    }
    for (const Soldier& soldier : squad.All())
    {
        if (soldier.alive && !soldier.downed && soldier.member >= 0 && SoldierTeam(soldier) == team) ++alive;
    }
    return alive;
}

int Game::RaycastHumans(Ray ray, float minDistance, float maxDistance, float& distance, HitZone& zone) const
{
    // Дэлгэц дээр харагдаж буй байрлалаар (буудагчийн дэлгэц үнэн: нөгөө талын дүр 0.1 с хоцорч жигд харагддаг),
    // биеийн байрлалтай тааруулсан толгой, цээж, гэдэс, гар, хөлийн хүрээгээр (Hitbox.h)
    int best = -1;
    distance = maxDistance;
    auto test = [&](Vector3 feet, float facing, BodyPosture posture, int code) {
        if (RaycastBody(ray, feet, facing, posture, minDistance, distance, zone)) best = code;
    };
    auto testFigure = [&](const RemoteFigure& figure, int code) {
        Vector3 feet;
        float facing = 0.0f;
        BodyPosture posture = BodyPosture::Stand;
        if (figure.alive && RemoteBody(figure, feet, facing, posture)) test(feet, facing, posture, code);
    };
    if (!coopGuest)
    {
        for (int slot = 0; slot < Net::kMaxGuests; ++slot)
        {
            if (guests[slot].active && IsEnemy(slot + 1)) testFigure(guests[slot].figure, kGuestTarget - slot);
        }
        for (int i = 0; i < squad.Total(); ++i)
        {
            const Soldier& soldier = squad.All()[(size_t)i];
            if (!soldier.alive || SoldierTeam(soldier) == OwnTeam() || soldier.member < 0) continue;
            if (soldier.riding >= 0)
            {
                if (soldier.seatStyle == 3 || soldier.seatStyle == 5) continue; // бүхээг дотор
                test({ soldier.seat.x, soldier.seat.y - 0.9f, soldier.seat.z }, soldier.seatStyle == 6 ? soldier.seatHeading : soldier.mover.facing,
                     soldier.seatStyle == 6 ? BodyPosture::Stand : BodyPosture::Seated, i);
            }
            else test(soldier.mover.position, soldier.mover.facing, soldier.downed ? BodyPosture::Downed : BodyPosture::Stand, i);
        }
    }
    else
    {
        // Зочин: хостын цэргийг тогтвортой дугаараар нь (Soldier::id) мэдэгдэнэ: хост дээр жагсаалт өөрчлөгдсөн ч зөв цэрэгт
        if (IsEnemy(0)) testFigure(hostFigure, (int)Net::kHostPlayer);
        for (int slot = 0; slot < Net::kMaxGuests; ++slot)
        {
            if (otherPlayers[slot].present && IsEnemy(slot + 1)) testFigure(otherPlayers[slot].figure, (int)Net::kGuestPlayerBase + slot);
        }
        for (size_t i = 0; i < hostSoldiers.size() && i < hostSoldierSide.size() && i < guestView.soldiers.size(); ++i)
        {
            if (hostSoldierSide[i] == 1 && guestView.soldiers[i].id != 0) testFigure(hostSoldiers[i], (int)guestView.soldiers[i].id);
        }
    }
    return best;
}

void Game::AutoFight(float dt)
{
    // Хамгийн ойрын харагдах дайсан (эсрэг багийн хүн эсвэл зомби) руу онилж буудна
    const Vector3 eye = Vector3Add(player.Position(), { 0.0f, 1.5f, 0.0f });
    Vector3 best = {};
    float bestDistance = 70.0f;
    auto consider = [&](Vector3 chest) {
        const float d = Vector3Distance(eye, chest);
        if (d < bestDistance && d > 1.0f)
        {
            const Vector3 direction = Vector3Scale(Vector3Subtract(chest, eye), 1.0f / d);
            if (world.RayDistance({ eye, direction }, d) >= d - 0.5f)
            {
                bestDistance = d;
                best = chest;
            }
        }
    };
    if (!coopGuest)
    {
        for (int slot = 0; slot < Net::kMaxGuests; ++slot)
        {
            const GuestPeer& peer = guests[slot];
            if (peer.active && peer.figure.alive && IsEnemy(slot + 1)) consider(Vector3Add(peer.figure.position, { 0.0f, 1.2f, 0.0f }));
        }
        for (const Soldier& soldier : squad.All())
        {
            // (зочны элсүүлсэн цэрэгт хүний сум тусахгүй: зөвхөн үндсэн дайчид)
            if (soldier.alive && SoldierTeam(soldier) != OwnTeam() && soldier.member >= 0)
            {
                consider(Vector3Add(soldier.mover.position, { 0.0f, 1.2f, 0.0f }));
            }
        }
    }
    else
    {
        if (hostFigure.alive && IsEnemy(0)) consider(Vector3Add(hostFigure.position, { 0.0f, 1.2f, 0.0f }));
        for (int slot = 0; slot < Net::kMaxGuests; ++slot)
        {
            const OtherPlayer& other = otherPlayers[slot];
            if (other.present && other.figure.alive && IsEnemy(slot + 1)) consider(Vector3Add(other.figure.position, { 0.0f, 1.2f, 0.0f }));
        }
        for (size_t i = 0; i < hostSoldiers.size() && i < hostSoldierSide.size(); ++i)
        {
            if (hostSoldierSide[i] == 1 && hostSoldiers[i].alive) consider(Vector3Add(hostSoldiers[i].position, { 0.0f, 1.2f, 0.0f }));
        }
    }
    const int zombie = horde.Nearest(player.Position(), bestDistance);
    if (zombie >= 0) consider(horde.At(zombie).Chest());
    if (bestDistance >= 70.0f) return;

    const Camera3D& view = camera.Get();
    const Vector3 direction = Vector3Normalize(Vector3Subtract(best, view.position));
    const float wantedYaw = std::atan2(direction.x, direction.z);
    const float wantedPitch = -std::asin(std::clamp(direction.y, -1.0f, 1.0f));
    const float pull = 1.0f - std::exp(-9.0f * dt);
    camera.AddView(std::remainder(wantedYaw - camera.Yaw(), 2.0f * PI) * pull, (wantedPitch - camera.Pitch()) * pull);
    const bool aligned = std::fabs(std::remainder(wantedYaw - camera.Yaw(), 2.0f * PI)) < 0.08f;
    autoFire = aligned && arsenal.UsesAmmo();
    if (arsenal.Current() == WeaponType::Knife || arsenal.Current() == WeaponType::Grenade)
    {
        arsenal.Select(arsenal.SlotWeapon(std::min(2, arsenal.SlotCount() - 1))); // галт зэвсэг
    }
}

void Game::GuestTakeOver(int slot, int index, bool leaveDead, bool hold)
{
    GuestPeer& peer = guests[slot];
    RemoteFigure& guestFigure = peer.figure;
    // Хост: зочин index дахь AI гишүүнийхээ биед орно; зочны хуучин бие тэр гишүүн болж (AI) үлдэнэ,
    // унасан бол унасан хэвээр. Хостын SwitchMember-тэй ижил солилцоо.
    Soldier& body = squad.All()[(size_t)index];
    const Vector3 position = body.mover.position;
    const float health = body.health;
    const int member = body.member;
    body.mover.position = guestFigure.position;
    body.mover.facing = guestFigure.facing;
    body.member = guestFigure.member;
    body.health = leaveDead ? 0.0f : std::max(1.0f, peer.health);
    body.alive = !leaveDead;
    body.deathTimer = 0.0f;
    body.holding = hold && !leaveDead;
    body.holdPoint = guestFigure.position;
    body.routeFrom = body.routeTo = -2;
    body.stuckTimer = 0.0f;
    body.bestDistance = 0.0f;
    body.moving = false;
    body.riding = -1;
    body.boarding = false;
    body.seatStyle = 0;
    body.frozen = 0.0f;
    net.To(slot);
    net.SendTakeover(position, health, member);
    TraceLog(LOG_INFO, "COOP: guest moved to member %d (left %s)", member, leaveDead ? "dead" : "as AI");
    // Зочин шинэ биендээ орох хүртэл (дараагийн GuestState) хуучин байрлалаар нь онохгүй
    guestFigure.position = position;
    guestFigure.target = position;
    guestFigure.member = (uint8_t)member;
    peer.health = health;
    peer.ResetHealthCheck(); // шинэ бие: хостын давхар тооцоо түүний амиар (дараагийн мэдээгээр)
    peer.forcedDown = false;
}

void Game::GuestTeamInput()
{
    // Зочин: өөрийн баг (хост дээрх AI гишүүд). Дараалал нь HUD-ын багийн карттай ижил: өөрөө, дараа нь гишүүд.
    guestSwitchTimer = std::max(0.0f, guestSwitchTimer - GetFrameTime());
    int order[3] = { activeMember, -1, -1 };
    bool alive[3] = { true, false, false };
    int count = 1;
    for (const Net::SoldierState& s : guestView.soldiers)
    {
        if (!s.guest || s.member < 0 || count >= 3) continue;
        order[count] = s.member;
        alive[count] = s.alive == 1; // (2: унасан — тэр биед шилжихгүй)
        ++count;
    }
    if (InKeyPressed(KEY_H) && !garage.IsDriving())
    {
        holdMark[activeMember] = !holdMark[activeMember];
        if (holdMark[activeMember]) ChatterPlayer(VoiceLine::Hold, true);
        SetNotice(holdMark[activeMember] ? "ЭНД БАЙНА — өөр гишүүн рүү шилжинэ үү (Tab)" : "ЭНД БАЙХ ТУШААЛ ЦУЦЛАГДЛАА", 2.5f);
    }
    int target = -1;
    if (InKeyPressed(KEY_TAB))
    {
        // Хостынхтой адил дугаарын дарааллаар дараагийн амьд гишүүн (жагсаалтын эхнийх биш: эс бөгөөс хоёр гишүүний
        // хооронд л эргэлдэнэ)
        for (int step = 1; step < kTeamSize && target < 0; ++step)
        {
            const int member = (activeMember + step) % kTeamSize;
            for (int i = 1; i < count; ++i)
            {
                if (order[i] == member && alive[i]) target = member;
            }
        }
        if (target < 0) SetNotice(count > 1 ? "Шилжих амьд дайчин алга" : "Дайчид тань хараахан ирээгүй байна", 2.0f);
    }
    for (int i = 1; i < count && InTouchMode(); ++i)
    {
        if (InKeyPressed(KEY_F1 + i) && alive[i]) target = order[i];
    }
    if (target >= 0 && guestSwitchTimer <= 0.0f && !garage.IsDriving() && player.IsAlive())
    {
        net.SendGuestSwitch(target, holdMark[activeMember]);
        holdMark[activeMember] = false;
        guestSwitchTimer = 1.0f;
    }
}

void Game::TakeOverBattle()
{
    // Тулааны үеэр хост тасарсан (санамсаргүй ч байж болно): шууд ялагдал биш, тулаан тулаанаараа шийдэгдэнэ.
    // Энэ төхөөрөмж ертөнцийг (хостын ахицаар) үргэлжлүүлж, хоёр багийн дайчдыг сүүлийн байрлал, амиар нь
    // байрлуулна: хостын үндсэн дайчдыг AI тулалдуулна. Серверт энэ тоглогч зочин хэвээр (LeaveRoom биш): үр дүнг
    // тулаан дуусахад мэдэгдэнэ. Хост санаатай гарсан бол сервер аль хэдийн зочныг ялсанд тооцсон.
    struct Fighter
    {
        int member;
        Vector3 position;
        float facing, health;
    };
    std::vector<Fighter> enemies, allies;
    if (hostFigure.alive) enemies.push_back({ hostFigure.member, hostFigure.position, hostFigure.facing, guestView.host.health });
    for (const Net::SoldierState& s : guestView.soldiers)
    {
        if (s.member < 0 || s.alive == 0) continue;
        const float health = s.alive == 2 ? 10.0f : s.health; // унасан: бага амьтай
        (s.guest ? allies : enemies).push_back({ s.member, s.position, s.facing, health });
    }
    const int province = Account::RoomProvince() >= 0 ? Account::RoomProvince() : provinceIndex;
    if (enemies.empty() || province < 0 || province >= (int)progress.stages.size())
    {
        // Хостын баг аль хэдийн унасан: шууд ялна (сервер 60 секунд хүлээгээд баталгаажуулна)
        net.Stop();
        hostGone = true;
        battleActive = false;
        Account::ReportBattle(true);
        SetNotice("Хост гарлаа — ялалт баталгаажиж байна (1 минут хүртэл)", 6.0f);
        return;
    }
    StageSave stage;
    const bool hasStage = ParseStageText(Account::RoomStage(), stage);
    const Vector3 me = player.Position();
    const float myHealth = player.Health();
    const int coins = progress.coins, ammo = ammoReserve, enemySkin = hostFigure.skin;

    // Хамтарсан тоглолтоос гарна (серверт өрөөнөөс гарсан гэж мэдэгдэхгүй: тулааны үр дүн хүлээгдэж байна)
    net.Stop();
    coopGuest = false;
    ResetGuests();
    waitingForReply = false;
    horde.SetPuppet(false);
    StartMission(province, hasStage ? &stage : nullptr); // өөрийн хадгалалтыг өөрчлөхгүй
    progress.coins = coins;
    ammoReserve = ammo;

    // Өөрийн баг: удирдаж буй дайчин ба AI гишүүд сүүлийн байрлалдаа (тэр үед унасан гишүүд үхсэн)
    player.Teleport(me);
    if (myHealth < player.MaxHealth()) player.TakeDamage(player.MaxHealth() - std::max(1.0f, myHealth));
    for (Soldier& soldier : squad.All())
    {
        if (soldier.member < 0 || soldier.guestTeam) continue;
        const auto ally = std::find_if(allies.begin(), allies.end(), [&](const Fighter& f) { return f.member == soldier.member; });
        if (ally == allies.end())
        {
            soldier.alive = false;
            soldier.health = 0.0f;
            soldier.deathTimer = 10.0f; // (аль хэдийн хэвтэж байна)
            continue;
        }
        soldier.mover.position = ally->position;
        soldier.mover.facing = ally->facing;
        soldier.health = std::clamp(ally->health, 1.0f, soldier.maxHealth);
    }
    // Хостын баг: AI дайчид (дайсны тал)
    for (const Fighter& enemy : enemies)
    {
        squad.AddGuestFighter(guestSlot, enemy.member, enemy.position, enemy.facing, std::max(1.0f, enemy.health), 0.0f);
    }
    BattleGuest().figure.skin = (uint8_t)enemySkin; // дайсны 1-р дайчны дүр (SetLeaderSkins)
    SetDuelTeams();
    battleActive = true;
    BattleGuest().teamSpawned = true;
    takeoverBattle = true;
    takeoverTimer = 300.0f;
    takeoverCooldown = 3.0f;
    TraceLog(LOG_INFO, "BATTLE: host left, guest took over (%d enemies, %d allies)", (int)enemies.size(), (int)allies.size());
    TraceLog(LOG_INFO, "STEP: opponent_left the host is gone, this guest keeps fighting the host's AI");
    SetNotice("Хост тасарлаа — түүний багийг AI удирдана. Тулааныг үргэлжлүүл!", 5.0f);
}

void Game::WinBattleAsHost()
{
    // Ялагчийн үхсэн дайчид сэргэнэ; зочны баг арилна, өрөө дараагийн зочныг хүлээнэ
    battleActive = false;
    for (Soldier& soldier : squad.All())
    {
        if (soldier.member >= 0 && !soldier.guestTeam && !soldier.alive)
        {
            soldier.alive = true;
            soldier.health = soldier.maxHealth;
            soldier.deathTimer = 0.0f;
        }
    }
    // Ялагдсан багийн элсүүлсэн цэргүүд ялагчид шилжинэ
    for (Soldier& soldier : squad.All())
    {
        if (soldier.guestTeam && soldier.member < 0 && soldier.alive)
        {
            soldier.guestTeam = false;
            soldier.guestOwner = -1;
        }
    }
    squad.RemoveGuestTeam();
    BattleGuest().teamSpawned = true; // ялагдсан зочин гартал (UpdateCoopMission) дахин үүсгэхгүй
    guestDefeated = true;
    SetNotice("ТУЛААНД ЯЛЛАА! Дайсны баг бүгд унав — дайчид тань сэргэлээ", 4.0f);
}

void Game::MigrateToHost()
{
    // Зочин ялав: энэ төхөөрөмжийн ертөнц (тулалдсан газар, зомби, унаа, хаалга, цаг агаар) тэр чигээрээ үргэлжилнэ:
    // аймгийг дахин ачаалахгүй. Хост тооцдог байсан зүйлсийг энд шилжүүлнэ: даалгаврын ахиц (хостын StageSync), зомбины
    // AI, өөрийн баг (сүүлийн snapshot-ын байрлалд; унасан, үхсэн нь сэргэнэ: хост ялах үеийнхтэй ижил), ялагдсан хостын
    // амьд элсүүлсэн цэргүүд (сервер ч тэднийг ялагчид өгдөг).
    const int province = Account::RoomProvince();
    if (province < 0 || province >= (int)progress.stages.size() || province != provinceIndex)
    {
        ReturnToMap();
        return;
    }
    struct Body
    {
        int member;
        Vector3 position;
        float facing, health;
        bool standing, guest;
    };
    std::vector<Body> team, recruits;
    for (const Net::SoldierState& s : guestView.soldiers)
    {
        if (s.alive == 0) continue;
        const Body body = { s.member, s.position, s.facing, s.health, s.alive == 1, s.guest != 0 };
        if (s.member >= 0)
        {
            if (s.guest) team.push_back(body);
        }
        else if (s.alive == 1)
        {
            recruits.push_back(body); // өөрийн (Gold-ийн, элсүүлсэн) ба ялагдсан хостын цэргүүд
        }
    }
    const float zombieSpeed = guestView.zombieSpeed;

    LeaveCoop(); // (CurrentRoomRole нь Host болсон тул өрөөнөөс гарахгүй; зомби хүүхэлдэй биш болно)
    for (int i = 0; i < garage.Count(); ++i) garage.ClearRemote(i); // хостын хөдөлгөдөг байсан унаа: энгийн, зогсоол
    hostFigure = RemoteFigure{};
    for (OtherPlayer& other : otherPlayers) other = OtherPlayer{};
    hostSoldiers.clear();
    hostSoldierSide.clear();
    guestView = Net::Snapshot{};
    battleActive = hostGone = takeoverBattle = verdictPending = skirmish = false;
    horde.SetSpeedMultiplier(std::max(1.0f, zombieSpeed)); // (хостынхтой ижил: "хурдсалаа" гэж дахин мэдэгдэхгүй)

    // Даалгаврын ахиц: хостоос авсан (guestStage) энэ тоглогчийн хадгалалт болно
    progress.stages[(size_t)province] = guestStage;
    mission.BindSave(progress.stages[(size_t)province]);

    // Өөрийн баг: тулалдаж байсан байрлалдаа, бүгд амьд
    if (!player.IsAlive() || player.IsDowned())
    {
        player.Assume(player.Position(), player.Facing(), player.MaxHealth(), player.MaxHealth());
    }
    squad.Reset(0, player.Position(), world);
    teamVehicle = -1;
    garage.SetEscort(-1);
    for (int member = 0; member < kTeamSize; ++member)
    {
        if (member == activeMember) continue;
        const auto body = std::find_if(team.begin(), team.end(), [&](const Body& b) { return b.member == member; });
        Vector3 position = body != team.end() ? body->position
                                              : Vector3{ player.Position().x + (member == kSniperMember ? 3.5f : -3.5f),
                                                         player.Position().y, player.Position().z - 3.0f };
        if (body == team.end())
        {
            world.ResolveHorizontal(position, config.playerRadius, config.playerHeight, 0.0f);
            position.y = world.GroundHeight(position.x, position.z);
        }
        squad.AddMember(member, position, body != team.end() ? body->facing : player.Facing(), player.MaxHealth(), player.MaxHealth());
        Soldier& soldier = squad.All().back();
        if (body != team.end() && body->standing) soldier.health = std::clamp(body->health, 1.0f, soldier.maxHealth);
    }
    // Цэргүүд: эхний progress.soldiers нь Gold-оор авсан (үхвэл серверээс хасагдана), бусад нь элсүүлсэн
    int bought = 0;
    for (const Body& recruit : recruits)
    {
        squad.Add(recruit.position, recruit.facing);
        Soldier& soldier = squad.All().back();
        soldier.bought = recruit.guest && bought < progress.soldiers;
        bought += soldier.bought ? 1 : 0;
    }
    Save();
    SetNotice("ТУЛААНД ЯЛЛАА! Та одоо энэ өрөөний хост — даалгаврыг эндээс үргэлжлүүлнэ", 5.0f);
    TraceLog(LOG_INFO, "STEP: winner_continues as the new host in place, province %d, %d team bodies, %d recruits, at (%.0f, %.0f)",
             province + 1, (int)team.size(), (int)recruits.size(), player.Position().x, player.Position().z);
}

void Game::UpdateBattle(float dt)
{
    // Тулаанд унасан хүн богино хугацаа хүлээнэ (Team.h): AI дайчдынх SoldierSquad::SetBattle-аар
    player.SetDownDuration(battleActive ? kPvpDownTime : Player::kDownTime);
    // Хост: өрөөний ахиц, амьд элсүүлсэн цэргийн тоог серверт (зочин ялбал тэр үргэлжлүүлнэ)
    if (!coopGuest && Account::CurrentRoomRole() == Account::RoomRole::Host)
    {
        stageUploadTimer -= dt;
        if (stageUploadTimer <= 0.0f)
        {
            stageUploadTimer = 20.0f;
            int recruits = 0;
            for (const Soldier& soldier : squad.All()) recruits += soldier.alive && soldier.member < 0 ? 1 : 0;
            Account::UploadStage(StageText(progress.stages[(size_t)provinceIndex]), recruits);
        }
    }

    // Серверийн шийдвэр
    const Account::BattleResult result = Account::TakeBattleResult();
    if (result == Account::BattleResult::Won || result == Account::BattleResult::Lost || result == Account::BattleResult::Void)
    {
        TraceLog(LOG_INFO, "STEP: server_result %s (this player was the %s)",
                 result == Account::BattleResult::Won ? "won" : result == Account::BattleResult::Lost ? "lost" : "void",
                 coopGuest ? "guest" : "host");
    }
    if (result == Account::BattleResult::Won && coopGuest && Account::CurrentRoomRole() == Account::RoomRole::Host)
    {
        MigrateToHost();
        return;
    }
    if (result == Account::BattleResult::Won)
    {
        SetNotice(TextFormat("ТУЛААНЫ ЯЛАЛТ БАТАЛГААЖЛАА · %d Gold", Account::Gold()), 4.0f);
    }
    else if ((result == Account::BattleResult::Lost || result == Account::BattleResult::Void) && coopGuest)
    {
        const bool lost = result == Account::BattleResult::Lost;
        LeaveCoop();
        ReturnToMap();
        coopStatus = lost ? "Тулаанд ялагдлаа" : "Тулааны үр дүн зөрсөн: хүчингүй боллоо";
        OpenEndDialog(lost ? "ТУЛААНД ЯЛАГДЛАА" : "ТУЛААН ХҮЧИНГҮЙ БОЛЛОО",
                      lost ? "Таны 3 дайчин бүгд унав." : "Хоёр талын үр дүн зөрсөн тул тулаан тоологдсонгүй.", true);
        return;
    }
    else if (result == Account::BattleResult::Void)
    {
        SetNotice("Тулааны үр дүн зөрсөн тул хүчингүй боллоо", 4.0f);
    }
    if (coopGuest && hostGone && !verdictPending && !Account::BattlePending())
    {
        // Хост гарсны дараа хүлээх зүйлгүй боллоо (сервергүй тоглолт г.м.)
        LeaveCoop();
        ReturnToMap();
        coopStatus = "Хост тоглолтоос гарлаа";
        OpenEndDialog("ТОГЛОЛТ ДУУСЛАА", "Хост тоглолтоос гарлаа.", true);
        return;
    }

    if (!battleActive)
    {
        squad.SetBattle(false, {}, nullptr);
        autopilot = autoFire = false;
        idleTimer = 0.0f;
        return;
    }

    // 1 минут оролтгүй (санаатай зогссон, тасарсан төхөөрөмж): AI тулалдана
    idleTimer = InActivity() ? 0.0f : idleTimer + dt;
    const bool wasAuto = autopilot;
    autopilot = idleTimer >= 60.0f && player.IsAlive();
    if (autopilot && !wasAuto) SetNotice("Та 1 минут хөдлөөгүй: AI таны оронд тулалдаж байна", 4.0f);
    autoFire = false;
    if (autopilot) AutoFight(dt);

    if (coopGuest) return; // доорх нь хостын тооцоо

    // AI дайчдын бай: хоёр багийн үндсэн дайчид (элсүүлсэн цэрэг биш)
    // Бай бүрийн биеийн байрлал: AI зөвхөн харагдаж буй хэсэг рүү (цээж, толгой, хөл) онилж, суусан, хэвтсэн, хөдөлж
    // буй хүнийг онох магадлал бага
    std::vector<HumanTarget> humans;
    auto target = [](Vector3 feet, float facing, BodyPosture posture, float speed, int id, int team) {
        HumanTarget t;
        t.team = team;
        t.chest = BodyPartCenter(feet, facing, posture, 1);
        t.id = id;
        t.feet = feet;
        t.facing = facing;
        t.posture = posture;
        t.speed = speed;
        return t;
    };
    const bool enclosed = garage.IsDriving() && SpecFor(garage.At(garage.Driven()).type).enclosed; // бүхээг дотор: харагдахгүй
    if (player.IsAlive() && !enclosed)
    {
        const BodyPosture posture = player.IsRiding() ? BodyPosture::Stand
                                  : player.IsDowned() ? BodyPosture::Downed
                                  : player.GetStance() == Stance::Prone  ? BodyPosture::Prone
                                  : player.GetStance() == Stance::Crouch ? BodyPosture::Crouch : BodyPosture::Stand;
        humans.push_back(target(player.Position(), player.Facing(), posture, player.HorizontalSpeed(), kHostTarget, TeamOf(0)));
    }
    for (int i = 0; i < squad.Total(); ++i)
    {
        const Soldier& soldier = squad.All()[(size_t)i];
        if (!soldier.alive || soldier.member < 0) continue;
        if (soldier.riding >= 0 && (soldier.seatStyle == 3 || soldier.seatStyle == 5)) continue; // бүхээг дотор
        const Vector3 feet = soldier.riding >= 0 ? Vector3{ soldier.seat.x, soldier.seat.y - 0.9f, soldier.seat.z } : soldier.mover.position;
        const BodyPosture posture = soldier.riding >= 0 ? (soldier.seatStyle == 6 ? BodyPosture::Stand : BodyPosture::Seated)
                                  : soldier.downed ? BodyPosture::Downed : BodyPosture::Stand;
        humans.push_back(target(feet, soldier.mover.facing, posture, soldier.speed, i, SoldierTeam(soldier)));
    }
    for (int slot = 0; slot < Net::kMaxGuests; ++slot)
    {
        const RemoteFigure& figure = guests[slot].figure;
        if (!guests[slot].active || !figure.alive) continue;
        Vector3 feet;
        float facing = 0.0f;
        BodyPosture posture = BodyPosture::Stand;
        if (RemoteBody(figure, feet, facing, posture)) humans.push_back(target(feet, facing, posture, figure.speed, kGuestTarget - slot, TeamOf(slot + 1)));
    }
    squad.SetBattle(true, std::move(humans), playerTeam);

    // Зочин унасан: амьд AI дайчныхаа байранд үргэлжлүүлнэ
    takeoverCooldown = std::max(0.0f, takeoverCooldown - dt);
    for (int slot = 0; slot < Net::kMaxGuests && takeoverCooldown <= 0.0f; ++slot)
    {
        if (!guests[slot].active || guests[slot].figure.alive) continue;
        const std::vector<Soldier>& soldiers = squad.All();
        for (size_t i = 0; i < soldiers.size(); ++i)
        {
            if (soldiers[i].guestOwner != slot || !soldiers[i].alive || soldiers[i].member < 0) continue;
            TraceLog(LOG_INFO, "BATTLE: guest %d took over a fighter (%.0f hp)", slot, soldiers[i].health);
            GuestTakeOver(slot, (int)i, true, false);
            takeoverCooldown = 3.0f;
            break;
        }
    }

    if (skirmish)
    {
        UpdateSkirmishResult(dt);
        return;
    }

    // Зочин ирж (газрын зургаа ачаалж) багаа үүсгэтэл ялалтыг шалгахгүй. Удаан утас ч ачаалах хугацаа (150 с) өнгөрвөл
    // зочинд мэдэгдэж гаргана (сервер түүнийг холбогдоогүй гэж тооцож төлбөрийг буцаана), тулаан болохгүй.
    if (!BattleGuest().teamSpawned)
    {
        battleWaitTimer += WallDt();
        if (battleWaitTimer > 150.0f && !AnyGuest())
        {
            TraceLog(LOG_INFO, "BATTLE: guest never arrived, sent away");
            TraceLog(LOG_INFO, "STEP: guest_kicked %s did not arrive in 150 s", joinRequester.c_str());
            net.SendGuestKick();
            battleActive = false;
            battleWaitTimer = 0.0f;
            SetNotice(joinRequester + " ачаалж амжсангүй — тулаан болсонгүй", 3.5f);
        }
        return;
    }
    battleWaitTimer = 0.0f;

    // Тасарсан хостын багийг AI тулалдуулж буй (энэ тоглогч серверт зочин): бүгд унавал эсвэл 5 минут өнгөрвөл ялна
    if (takeoverBattle)
    {
        takeoverTimer -= WallDt();
        if (takeoverCooldown <= 0.0f && (TeamStanding(1) == 0 || takeoverTimer <= 0.0f))
        {
            TraceLog(LOG_INFO, "BATTLE: absent host's team %s", takeoverTimer <= 0.0f ? "timed out" : "down");
            takeoverBattle = false;
            Account::ReportBattle(true, true);
            WinBattleAsHost();
            if (takeoverTimer <= 0.0f) SetNotice("5 минут өнгөрлөө: хост эргэж ирээгүй тул та ялна", 4.0f);
        }
        return;
    }
    // Зогсож буй дайчингүй болсон баг ялагдана (унасныг босгох хүн үлдээгүй). Хоёулаа зэрэг бол тэнцээ (хэдэн
    // секунд хүлээнэ: тэр хооронд аль нэг нь боссон байж болно).
    const int hostStanding = TeamStanding(0), guestStanding = TeamStanding(1);
    battleDrawTimer = hostStanding == 0 && guestStanding == 0 ? battleDrawTimer + dt : 0.0f;
    if (takeoverCooldown <= 0.0f && guestStanding == 0 && hostStanding > 0)
    {
        if (AnyGuest()) net.SendBattleOver(0);
        Account::ReportBattle(false, !AnyGuest() || guestWasAbsent);
        TraceLog(LOG_INFO, "BATTLE: host won");
        TraceLog(LOG_INFO, "STEP: result host won, the host continues%s", guestWasAbsent || !AnyGuest() ? " (guest was gone)" : "");
        WinBattleAsHost();
    }
    else if (hostStanding == 0 && guestStanding > 0)
    {
        LoseBattleAsHost();
    }
    else if (battleDrawTimer > 3.0f)
    {
        TraceLog(LOG_INFO, "BATTLE: both teams down, draw");
        TraceLog(LOG_INFO, "STEP: result draw");
        if (AnyGuest()) net.SendBattleOver(2);
        Account::ReportBattleUndecided();
        battleActive = false;
        battleDrawTimer = 0.0f;
        SetNotice("ТЭНЦЭЭ: хоёр баг зэрэг унав — тулаан хүчингүй", 4.0f);
    }
}

void Game::ResumeGuestBody(int slot)
{
    // Зочны дүрийн гишүүнтэй ижил (тасрахад үлдсэн бие), эсвэл бусад зогсож буй гишүүн. Хэн ч үлдээгүй бол зочин
    // унасанд тооцогдоно (шинэ бүтэн бие авч тулааныг дахин эхлүүлэхгүй).
    std::vector<Soldier>& soldiers = squad.All();
    GuestPeer& peer = guests[slot];
    int pick = -1;
    for (int i = 0; i < (int)soldiers.size(); ++i)
    {
        const Soldier& s = soldiers[(size_t)i];
        if (!s.guestTeam || s.guestOwner != slot || s.member < 0 || !s.alive || s.downed) continue;
        if (pick < 0 || s.member == (int)peer.figure.member) pick = i;
        if (s.member == (int)peer.figure.member) break;
    }
    if (pick < 0)
    {
        TraceLog(LOG_INFO, "BATTLE: rejoined guest has no standing fighter left");
        peer.forcedDown = true;
        return;
    }
    const Soldier body = soldiers[(size_t)pick];
    soldiers.erase(soldiers.begin() + pick);
    net.To(slot);
    net.SendTakeover(body.mover.position, body.health, body.member);
    peer.figure.position = peer.figure.target = body.mover.position;
    peer.figure.member = (uint8_t)body.member;
    peer.health = body.health;
    peer.ResetHealthCheck();
    TraceLog(LOG_INFO, "BATTLE: rejoined guest took back member %d (%.0f hp)", body.member, body.health);
}

void Game::LoseBattleAsHost()
{
    // Тулаан: хостын үндсэн баг унав, зочин ялна (сервер түүнийг шинэ хост болгоно). Энэ тоглогч өрөөнөөс гарах тул
    // relay-ийн хост байраа хэдэн секундын дараа (BattleOver зочинд хүрсний дараа) суллана: эс бөгөөс шинэ хосттой
    // байраа булаалдана.
    TraceLog(LOG_INFO, "BATTLE: host team down, guest won");
    TraceLog(LOG_INFO, "STEP: result host team down, guest won (connected %d)", (int)net.Connected());
    // Эцсийн байдал (манай баг унасан) зочинд: эс бөгөөс түүний сүүлийн snapshot-д манай дайчин зогсож байгаа тул
    // зочны шалгалт (GuestViewVerdict) "шийдэгдээгүй" гэж үзэж тулаан хүчингүй болно. Lost-д ч 3 с илгээсээр байна.
    coopSendTimer = 0.0f;
    SendHostSnapshot(0.0f);
    net.SendBattleOver(1);
    Account::ReportBattle(true, !AnyGuest() || guestWasAbsent); // (зочин тасарсан: түүний AI баг ялсан)
    battleActive = false;
    netStopTimer = 3.0f;
    Save();
    state = GameState::Lost;
}

void Game::AcceptGuest()
{
    const int slot = pendingSlot;
    net.AnswerJoin(slot, true, provinceIndex);
    joinRequestPending = false;
    if (BattleRoom(joinCoop) && guestSlot != slot)
    {
        // Тулаан: дахин холбогдсон ижил тоглогч өөр дугаар авсан бол багаа авна; шинэ тоглогчид хуучин баг устана (доор)
        GuestPeer& previous = BattleGuest();
        if (SamePlayer(previous.teamOwner, previous.teamOwnerPlayer, joinRequester, net.SlotPlayer(slot)))
        {
            squad.ReownGuestTeam(guestSlot, slot);
            guests[slot].teamSpawned = previous.teamSpawned;
            guests[slot].teamOwner = previous.teamOwner;
            guests[slot].teamOwnerPlayer = previous.teamOwnerPlayer;
            guests[slot].memberHealth = previous.memberHealth;
        }
        else if (squad.HasGuestTeam(guestSlot))
        {
            squad.RemoveGuestTeam(guestSlot);
        }
        ResetGuest(guestSlot);
        previous.teamSpawned = false;
        previous.teamOwner.clear();
        previous.teamOwnerPlayer = -1;
    }
    if (BattleRoom(joinCoop)) guestSlot = slot;
    GuestPeer& peer = guests[slot];
    peer.joined = true;
    peer.active = false;
    peer.name = joinRequester;
    peer.player = net.SlotPlayer(slot);
    if (BattleRoom(joinCoop)) SetDuelTeams();
    else AddToRoomTeams(slot + 1);
    peer.figure = RemoteFigure{};
    peer.setup = PendingGuestSetup{};
    peer.hitTokens = 16.0f;
    peer.blastTokens = 3.0f;
    rosterDirty = true;
    // (Серверт "зочин холбогдлоо" гэж зочин ертөнцөд ирсний дараа (анхны GuestState) мэдэгдэнэ: ачаалж чадаагүй, хэт
    // удаан ачаалсан зочны төлбөр буцна, тулаан тоологдохгүй.)
    peer.ResetHealthCheck();
    peer.forcedDown = false;
    peer.suspicion = 0;
    peer.humanTokens = 24.0f;
    guestWasAbsent = false;
    guestDefeated = false;
    battleDrawTimer = 0.0f;
    netStopTimer = -1.0f;
    guestBoughtLost = 0;
    // Өмнөх (өөр) зочны үлдсэн AI баг: тэр гарсан ч тулаанд үлдсэн байж болно. Шинэ зочинд өөрийн бүтэн баг (түүний
    // дэргэд) үүснэ. Ижил зочин дахин холбогдвол багаа (унасан гишүүдтэй нь) хэвээр авна.
    if (squad.HasGuestTeam(slot) && !SamePlayer(peer.teamOwner, peer.teamOwnerPlayer, joinRequester, peer.player))
    {
        TraceLog(LOG_INFO, "COOP: removed the previous guest's team");
        squad.RemoveGuestTeam(slot);
    }
    // Ижил зочин Gold-той тулаанд буцаж ирэв (баг нь үлдсэн). Хамтын тоглолтод баг нь гарахад устаж, шинээр үүснэ.
    peer.rejoined = peer.keepRecruits = (battleActive || BattleRoom(joinCoop)) && !skirmish && squad.HasGuestMembers(slot);
    if ((Account::CurrentRoomRole() == Account::RoomRole::Host && !joinCoop) || options.battleTest)
    {
        TraceLog(LOG_INFO, "BATTLE: guest %s joined, battle started", joinRequester.c_str());
        TraceLog(LOG_INFO, "STEP: battle_start vs %s", joinRequester.c_str());
        battleActive = true;
        peer.teamSpawned = squad.HasGuestMembers(slot); // (дахин холбогдсон зочин: баг нь байгаа)
        battleWaitTimer = 0.0f;
        takeoverCooldown = 3.0f;
        Account::RefreshRoom(); // тулааны дугаар
        SetNotice(joinRequester + " өрөөнд орж ирлээ — ТУЛААН! Эсрэг багийн 3 дайчныг ал", 4.0f);
    }
    else
    {
        SetNotice(joinCoop && Account::Enabled() ? joinRequester + TextFormat(" нэгдлээ — ХАМТ ТОГЛОЛТ: үеийг хамт давбал хүн бүр %d Gold",
                                                                              Account::CoopReward())
                                                 : joinRequester + " нэгдлээ", 4.0f);
    }
}

void Game::UpdateCoopMission(float dt)
{
    // ---- Хост: хүсэлтэд хариулах, зочныг бай болгох, snapshot илгээх ----
    if (!coopGuest)
    {
        PumpJoinQueue();
        if (joinRequestPending)
        {
            // Нээлттэй өрөө: зочин урилгагүй орно (сервер Gold-ийг шалгаж тасалбар өгсөн). Туршилт: автоматаар.
            const bool autoAccept = (options.screenshotPath && options.coopTest) ||
                                    (Account::CurrentRoomRole() == Account::RoomRole::Host && !joinCoop);
            if (InKeyPressed(KEY_Y) || autoAccept) AcceptGuest();
            else if (InKeyPressed(KEY_N))
            {
                net.AnswerJoin(pendingSlot, false, provinceIndex);
                joinRequestPending = false;
            }
        }
        for (int slot = 0; slot < Net::kMaxGuests; ++slot)
        {
            GuestPeer& peer = guests[slot];
            if (peer.active && !net.SlotConnected(slot)) peer.active = false;
            peer.humanTokens = std::min(24.0f, peer.humanTokens + 24.0f * dt);
            peer.hitTokens = std::min(16.0f, peer.hitTokens + 14.0f * dt);
            peer.blastTokens = std::min(3.0f, peer.blastTokens + 1.0f * dt);
            peer.recruitCooldown = std::max(0.0f, peer.recruitCooldown - dt);
            peer.healCooldown = std::max(0.0f, peer.healCooldown - dt);
            if (peer.setup.pending)
            {
                peer.setup.waited += dt;
                const bool serverKnows = Account::RoomGuestSoldiers(net.SlotPlayer(slot)) >= 0;
                const bool noServer = Account::CurrentRoomRole() != Account::RoomRole::Host;
                if (peer.active && (serverKnows || noServer || peer.setup.waited > 6.0f)) ApplyGuestSetup(slot);
            }
            if (!peer.active && peer.vehicle >= 0)
            {
                garage.ClearRemote(peer.vehicle); // зочин гарсан: унаа зогсож үлдэнэ
                peer.vehicle = -1;
            }
            if (peer.active) AdvanceRemoteFigure(peer.figure, dt);
            horde.SetRemoteTarget(slot, peer.active && peer.figure.alive && !(peer.figure.flags & Net::kRiding), peer.figure.position);
            // Зочны үлдсэн хоёр дайчин: зочныг дагаж байлдана (хост тооцоолж, snapshot-оор зочинд харагдана).
            // (Зочны Gold-оор авсан цэргүүд (ApplyGuestSetup) түрүүлж үүссэн байж болно: тэд үндсэн дайчид биш.)
            if (peer.active && !squad.HasGuestMembers(slot) && !peer.teamSpawned)
            {
                squad.AddGuestTeam(slot, peer.figure.member, peer.figure.position, world, peer.memberHealth);
                peer.teamOwner = peer.name;
                peer.teamOwnerPlayer = peer.player;
                TraceLog(LOG_INFO, "COOP: guest team spawned for %s (slot %d, battle %d)", peer.name.c_str(), slot, (int)battleActive);
                peer.teamSpawned = battleActive; // тулаанд: унасан дайчид дахин үүсэхгүй
            }
            else if (!peer.active && squad.HasGuestTeam(slot) && (!battleActive || skirmish))
            {
                squad.RemoveGuestTeam(slot); // (тулаанд: тасарсан зочны багийг AI тулалдуулна)
            }
            // (Gold-той тулааны дараа зочин гартал дахин үүсгэхгүй; найзуудын тулаанд унасан дайчид дуустал үүсэхгүй)
            if (skirmish && peer.active) peer.teamSpawned = true;
            else if (!peer.active && (!battleActive || skirmish)) peer.teamSpawned = false;
            squad.SetGuestLeader(slot, peer.active, peer.figure.position);
        }
        const int guestCount = GuestCount();
        // Тоглогч нэмэгдэх бүрд зомби бат бөх (хоёр тоглогчтой: 1.4)
        horde.SetHealthScale(guestCount > 0 && !battleActive ? 1.0f + 0.4f * (float)guestCount : 1.0f);
        stageSyncTimer -= dt;
        if (guestCount > 0 && stageSyncTimer <= 0.0f)
        {
            stageSyncTimer = 2.0f;
            net.SendStageSync(StageText(progress.stages[(size_t)provinceIndex]));
        }
        rosterTimer -= dt;
        if (net.Connected() && (rosterDirty || rosterTimer <= 0.0f))
        {
            rosterDirty = false;
            rosterTimer = 5.0f;
            SendRoster();
        }
        // Туршилт (--skirmish): зочид ирмэгц тулаан эхэлнэ
        if (options.skirmishTest > 0 && !skirmishTestDone && guestCount >= options.skirmishGuests)
        {
            skirmishTestTimer += dt;
            if (skirmishTestTimer > 5.0f)
            {
                SetRoomMode(options.skirmishTest == 2 ? RoomMode::Free : RoomMode::Teams);
                StartSkirmish();
                skirmishTestDone = skirmish; // (хэн нэгэн ачаалж байвал дараа дахин оролдоно)
            }
        }
        return;
    }

    // ---- Зочин: хост тулаан дууслаа гэсэн бол өөрийн харж буйгаар шалгаж серверт мэдэгдэнэ ----
    if (verdictPending)
    {
        verdictTimer += dt;
        const int verdict = GuestViewVerdict();
        if (verdict >= 0)
        {
            if ((verdict == 1) != verdictHostSaysGuest) TraceLog(LOG_WARNING, "BATTLE: host's result differs from what this guest sees");
            TraceLog(LOG_INFO, "STEP: guest_report guest %s", verdict == 1 ? "won" : "lost");
            Account::ReportBattle(verdict == 1);
            verdictPending = false;
        }
        else if (verdictTimer > 4.0f)
        {
            // Энд хоёр баг амьд байсаар: хостын мэдэгдэлд итгэхгүй (сервер хүчингүй болгоно)
            TraceLog(LOG_WARNING, "BATTLE: undecided on this guest, reporting no winner");
            TraceLog(LOG_INFO, "STEP: guest_report undecided (both teams still standing here)");
            Account::ReportBattleUndecided();
            verdictPending = false;
        }
    }

    // ---- Зочин: хостын snapshot-оор зомбинуудыг хөдөлгөж, өөрийн байдлаа илгээнэ ----
    Net::Snapshot snapshot;
    if (net.TakeSnapshot(snapshot))
    {
        guestView = snapshot;
        dayClock = snapshot.dayClock; // хосттой ижил цаг
        // Хосттой ижил цаг агаар (зочин даалгавраа эхлүүлэхдээ санамсаргүй сонгосон байж болно). Нэгдмэгц шууд: эс бөгөөс
        // хост дээр цас хунгарласан байхад зочинд цас дөнгөж орж эхэлдэг байв.
        if (snapshot.weather >= 0 && snapshot.weather <= (int)WeatherKind::Dust)
        {
            environment.SyncWeather((WeatherKind)snapshot.weather, snapshot.snowCover, snapshot.wetness, snapshot.weatherClock, !guestWeatherSynced);
            if (!guestWeatherSynced) TraceLog(LOG_INFO, "COOP: weather %d from host (snow %.2f, wet %.2f)", snapshot.weather, snapshot.snowCover, snapshot.wetness);
            guestWeatherSynced = true;
        }
        horde.ApplySnapshot(snapshot.zombies, params, snapshot.host.sentAt);
        UpdateRemoteFigure(hostFigure, snapshot.host, dt, !guestPlaced);
        {
            // Бусад зочид
            bool seen[Net::kMaxGuests] = {};
            for (const Net::OtherPlayerState& other : snapshot.others)
            {
                if (other.slot >= Net::kMaxGuests) continue;
                seen[other.slot] = true;
                OtherPlayer& known = otherPlayers[other.slot];
                if (!known.present) TraceLog(LOG_INFO, "COOP: sees guest slot %d (%s)", (int)other.slot, rosterNames[other.slot].c_str());
                UpdateRemoteFigure(known.figure, other.avatar, dt, !known.present);
                known.present = true;
            }
            for (int i = 0; i < Net::kMaxGuests; ++i)
            {
                if (!seen[i]) otherPlayers[i] = OtherPlayer{};
            }
        }
        hostSoldiers.resize(snapshot.soldiers.size());
        hostSoldierSide.resize(snapshot.soldiers.size());
        for (size_t i = 0; i < snapshot.soldiers.size(); ++i)
        {
            const Net::SoldierState& s = snapshot.soldiers[i];
            // 1, 3: эсрэг багийн дайчин, элсүүлсэн цэрэг; 2, 4: өөрийн; 5: нэг багийн (өөр хүний) дайчин; 0: бусад цэрэг
            hostSoldierSide[i] = (int8_t)(s.guest ? (s.member < 0 ? 4 : 2)
                                          : s.team != OwnTeam() ? (s.member < 0 ? 3 : 1)
                                          : s.member < 0 ? 0 : 5);
        }
        for (size_t i = 0; i < snapshot.soldiers.size(); ++i)
        {
            const Net::SoldierState& s = snapshot.soldiers[i];
            Net::AvatarState a;
            a.position = s.position;
            a.facing = s.facing;
            a.speed = s.speed;
            a.held = (uint8_t)(s.member == kSniperMember ? HeldItem::Sniper : HeldItem::Rifle);
            a.member = (uint8_t)std::max<int>(0, s.member);
            a.flags = (uint8_t)((s.alive ? Net::kAlive : 0) | (s.aiming ? Net::kAiming : 0) | (s.alive == 2 ? Net::kDowned : 0));
            a.shots = s.shots;
            a.shotEnd = s.shotEnd;
            a.health = s.health;
            a.leaderSkin = (uint8_t)(s.guest ? progress.leaderSkin : s.skin); // зочны баг: өөрийн дүр
            a.sentAt = snapshot.host.sentAt;
            UpdateRemoteFigure(hostSoldiers[i], a, dt, false);
            hostSoldiers[i].seatStyle = s.vehicle >= 0 ? s.seatStyle : 0;
            hostSoldiers[i].seatOffset = Vector3Subtract(s.seat, s.position);
            if (s.vehicle < 0 || s.vehicle >= garage.Count())
            {
                hostSoldiers[i].seatVehicle = -1;
            }
            else
            {
                for (const Net::VehicleState& v : snapshot.vehicles)
                {
                    if ((int)v.index != s.vehicle) continue;
                    // Суудлыг хостын тэр агшны унаанаас хамааруулж (орон нутгийн тэнхлэгт) хадгална
                    const Vector3 d = Vector3Subtract(s.seat, v.position);
                    const float c = std::cos(v.heading), sn = std::sin(v.heading);
                    hostSoldiers[i].seatLocal = { d.x * c - d.z * sn, d.y, d.x * sn + d.z * c };
                    hostSoldiers[i].seatVehicle = s.vehicle;
                    break;
                }
                if (hostSoldiers[i].seatVehicle != s.vehicle) hostSoldiers[i].seatVehicle = -1; // (энэ snapshot-д унаа алга)
            }
        }
        // Унаа: хост бүх унааг хөдөлгөнө, зөвхөн зочны өөрийн жолоодож буйг энд тооцно.
        for (const Net::VehicleState& v : snapshot.vehicles)
        {
            if ((int)v.index == garage.Driven() || v.type >= (uint8_t)kVehicleTypeCount) continue;
            garage.MatchRemote(v.index, (VehicleType)v.type, v.position, v.heading); // (хоёр тал байрлуулахдаа зөрсөн бол)
            garage.SetRemote(v.index, v.position, v.heading, v.speed, v.steer, v.occupied != 0);
            garage.SyncHealth(v.index, v.health); // хост тооцсон (зочин зөвхөн өөрийн унааг гэмтээнэ)
        }
        // Хаалга: хостынхтой ижил (сая өөрөө өөрчилсөн хаалгыг хост хүлээн авах хүртэл хөндөхгүй)
        for (int i = 0; i < std::min(snapshot.doorCount, world.DoorCount()); ++i)
        {
            if (i == pendingDoor && pendingDoorTimer > 0.0f) continue;
            const bool open = (snapshot.doors[(size_t)(i / 8)] >> (i % 8)) & 1u;
            if (open != world.IsDoorOpen(i)) world.SetDoorOpen(i, open);
        }
        medKits.Replace(snapshot.medKits);
        if (!guestSetupSent)
        {
            // Хостод: өөрийн гишүүдийн амийн дээд хэмжээ, Gold-оор авсан цэргийн тоо (хост тэдгээрийг үүсгэнэ)
            guestSetupSent = true;
            // (туршилт: --soldiers N — Gold-оор авсан цэрэгтэй зочин)
            net.SendGuestSetup(player.MaxHealth(), options.screenshotPath && options.soldiers > 0 ? options.soldiers : progress.soldiers);
        }
        if (!guestPlaced)
        {
            // Эхний snapshot: хостоос ~250 м зайд (аймгийн хил дотор) гарч ирнэ; хүрэлцэхгүй бол ойртуулна
            guestPlaced = true;
            Vector3 spot = { snapshot.host.position.x + 2.5f, 0.0f, snapshot.host.position.z - 2.0f };
            const float start = (float)GetRandomValue(0, 359) * DEG2RAD;
            bool found = false;
            for (float distance = 250.0f; distance >= 100.0f && !found; distance -= 50.0f)
            {
                for (int k = 0; k < 16 && !found; ++k)
                {
                    const float angle = start + (float)k * (2.0f * PI / 16.0f);
                    const float x = snapshot.host.position.x + std::sin(angle) * distance;
                    const float z = snapshot.host.position.z + std::cos(angle) * distance;
                    if (!world.InsideBoundary(x, z) || world.InteriorAt(x, z) >= 0) continue;
                    spot = { x, 0.0f, z };
                    found = true;
                }
            }
            float facing = player.Facing();
            if (guestResume.valid && world.InsideBoundary(guestResume.position.x, guestResume.position.z))
            {
                // Дахин холбогдсон: тасрахын өмнөх газраа (дээвэр дээр ч), амь, сум, зоосоо авна
                spot = guestResume.position;
                facing = guestResume.facing;
                ammoReserve = guestResume.ammo;
                progress.coins = guestResume.coins;
                missionKills = guestResume.kills;
                player.Assume(spot, facing, std::min(guestResume.health, player.MaxHealth()), player.MaxHealth());
                TraceLog(LOG_INFO, "COOP: guest resumed at (%.0f, %.0f)", spot.x, spot.z);
            }
            else
            {
                TraceLog(LOG_INFO, "COOP: guest placed %.0f m from the host",
                         std::hypot(spot.x - snapshot.host.position.x, spot.z - snapshot.host.position.z));
                world.ResolveHorizontal(spot, config.playerRadius, config.playerHeight, 0.0f);
                spot.y = world.GroundHeight(spot.x, spot.z);
                player.Teleport(spot);
            }
            guestResume.valid = false;
            camera.Snap(spot);
            world.Stream(spot, true);
        }
    }
    pendingDoorTimer = std::max(0.0f, pendingDoorTimer - dt);
    horde.UpdatePuppets(dt);
    AdvanceRemoteFigure(hostFigure, dt);
    for (OtherPlayer& other : otherPlayers)
    {
        if (other.present) AdvanceRemoteFigure(other.figure, dt);
    }
    for (RemoteFigure& figure : hostSoldiers) AdvanceRemoteFigure(figure, dt);

    // Унасан зочин: хэдэн секундын дараа хостын дэргэд амилна (тулаанд: AI дайчныхаа байранд л)
    if (!player.IsAlive() && !battleActive)
    {
        guestRespawnTimer += dt;
        if (guestRespawnTimer > kGuestRespawnTime)
        {
            guestRespawnTimer = 0.0f;
            player.Reset(player.MaxHealth());
            Vector3 spot = { hostFigure.position.x + 2.0f, 0.0f, hostFigure.position.z + 2.0f };
            world.ResolveHorizontal(spot, config.playerRadius, config.playerHeight, 0.0f);
            spot.y = world.GroundHeight(spot.x, spot.z);
            player.Teleport(spot);
            camera.Snap(spot);
        }
    }

    coopSendTimer -= dt;
    if (coopSendTimer <= 0.0f && guestPlaced)
    {
        coopSendTimer = kCoopSendInterval;
        net.SendGuestState(LocalAvatar());
    }
}

void Game::SendHostSnapshot(float dt)
{
    if (coopGuest || !net.Connected()) return; // (зочин эхний snapshot-оор байрлаж байж өөрийн байдлыг илгээнэ)

    // Дэлбэрсэн торх, зочныг цохисон хохирол: шууд
    std::vector<int> exploded;
    barrels.TakeExploded(exploded);
    for (int index : exploded) net.SendBarrelExploded(index);
    for (int slot = 0; slot < Net::kMaxGuests; ++slot)
    {
        const float damage = horde.TakeRemoteDamage(slot);
        if (damage > 0.0f && net.SlotConnected(slot)) DamageGuest(slot, damage);
    }

    coopSendTimer -= dt;
    if (coopSendTimer > 0.0f) return;
    // Зочин нэмэгдэх бүрд зочин тус бүрийн давтамж буурна: хостын интернэтээр бүгдэд нь хүрэлцэнэ (5 зочин: 10/с).
    // Зочдод ээлжлэн тараана: нэг дор илгээвэл гарах дараалал дүүрч, сүүлийн зочдын snapshot хаягддаг.
    const int receivers = std::max(1, net.ConnectedCount());
    const float sendInterval = kCoopSendInterval * (1.0f + 0.25f * (float)(receivers - 1)) / (float)receivers;
    int sends = 0;
    while (coopSendTimer <= 0.0f && sends < receivers)
    {
        coopSendTimer += sendInterval;
        ++sends;
    }
    coopSendTimer = std::max(coopSendTimer, 0.0f); // (удаан кадр: хуримтлуулахгүй)

    Net::Snapshot snapshot;
    snapshot.host = LocalAvatar();
    for (const Soldier& soldier : squad.All())
    {
        Net::SoldierState s;
        s.id = soldier.id;
        s.position = soldier.mover.position;
        s.facing = soldier.mover.facing;
        s.speed = soldier.moving ? soldier.moveAmount * 6.0f : 0.0f;
        s.member = (int8_t)soldier.member;
        s.alive = soldier.alive ? (soldier.downed ? 2 : 1) : 0; // 2: унасан
        s.aiming = soldier.aimPose > 0.5f ? 1 : 0;
        s.shots = soldier.shots;
        s.shotEnd = soldier.shotEnd;
        s.vehicle = (int16_t)soldier.riding;
        s.seatStyle = (uint8_t)soldier.seatStyle;
        s.seat = soldier.seat;
        s.skin = (uint8_t)(soldier.guestOwner >= 0 ? guests[soldier.guestOwner].figure.skin : snapshot.host.leaderSkin);
        s.team = (uint8_t)SoldierTeam(soldier);
        s.health = soldier.health;
        snapshot.soldiers.push_back(s);
    }
    snapshot.doorCount = world.DoorCount();
    snapshot.doors.assign((size_t)(snapshot.doorCount + 7) / 8, 0);
    for (int i = 0; i < snapshot.doorCount; ++i)
    {
        if (world.IsDoorOpen(i)) snapshot.doors[(size_t)(i / 8)] |= (uint8_t)(1u << (i % 8));
    }
    snapshot.medKits = medKits.Positions();
    ObjectiveTexts(snapshot.objective, snapshot.detail);
    snapshot.hordeSmall = mission.QuotaSmall() - mission.KilledSmall();
    snapshot.hordeBig = mission.QuotaBig() - mission.KilledBig();
    snapshot.zombieSpeed = horde.SpeedMultiplier();
    snapshot.dayClock = dayClock;
    snapshot.weather = (int)environment.Weather();
    snapshot.snowCover = environment.SnowCover();
    snapshot.wetness = environment.Wetness();
    snapshot.weatherClock = environment.Time();

    // Зочин бүрд өөрийн хэсэг: түүний баг, бусад зочид, түүний эргэн тойрны зомбинууд
    for (int send = 0; send < sends; ++send)
    {
    int slot = snapshotSlot;
    for (int step = 0; step < Net::kMaxGuests; ++step)
    {
        slot = (slot + 1) % Net::kMaxGuests;
        if (slot == 0) ++snapshotCount;
        if (net.SlotConnected(slot)) break;
    }
    if (!net.SlotConnected(slot)) return;
    snapshotSlot = slot;
    const RemoteFigure& guestFigure = guests[slot].figure;
    // Унаа: хөдөлсөн, гэмтсэн, сууж яваа унааг л илгээнэ (хотод зуу гаруй унаа зогсож байдаг: snapshot-ыг багасгана).
    // Хоёр тал эхэндээ ижил байрлалд үүсгэдэг тул хөдлөөгүй унааг илгээх шаардлагагүй; гэхдээ snapshot
    // бүрд хэдэн унааг ээлжлэн илгээж, алдагдсан пакет, хожуу нэгдсэн зочныг нөхнө.
    snapshot.vehicles.clear();
    GuestPeer& target = guests[slot];
    target.sentVehiclePosition.resize((size_t)garage.Count(), { 1e9f, 0.0f, 0.0f });
    target.sentVehicleHealth.resize((size_t)garage.Count(), -1.0f);
    const int resendFrom = target.vehicleResend, resendCount = std::min(garage.Count(), 6);
    target.vehicleResend = garage.Count() > 0 ? (target.vehicleResend + resendCount) % garage.Count() : 0;
    for (int i = 0; i < garage.Count(); ++i)
    {
        const Vehicle& vehicle = garage.At(i);
        const bool occupied = i == garage.Driven() || i == teamVehicle || vehicle.remote;
        const float health = vehicle.wrecked ? 0.0f : vehicle.health;
        const bool changed = occupied || std::fabs(vehicle.speed) > 0.01f ||
                             Vector3Distance(vehicle.position, target.sentVehiclePosition[(size_t)i]) > 0.02f ||
                             health != target.sentVehicleHealth[(size_t)i];
        const bool resend = garage.Count() > 0 && (i - resendFrom + garage.Count()) % garage.Count() < resendCount;
        if (!changed && !resend) continue;
        target.sentVehiclePosition[(size_t)i] = vehicle.position;
        target.sentVehicleHealth[(size_t)i] = health;
        Net::VehicleState v;
        v.index = (uint8_t)i;
        v.type = (uint8_t)vehicle.type;
        v.position = vehicle.position;
        v.heading = vehicle.heading;
        v.speed = vehicle.speed;
        v.steer = vehicle.steer;
        v.occupied = occupied ? 1 : 0;
        v.health = health;
        snapshot.vehicles.push_back(v);
        if (snapshot.vehicles.size() >= 255) break;
    }
    std::size_t soldierIndex = 0;
    for (const Soldier& soldier : squad.All())
    {
        Net::SoldierState& s = snapshot.soldiers[soldierIndex++];
        s.guest = soldier.guestOwner == slot ? 1 : 0;
        s.foreign = soldier.guestTeam && soldier.guestOwner != slot ? 1 : 0;
    }
    snapshot.others.clear();
    for (int other = 0; other < Net::kMaxGuests; ++other)
    {
        if (other == slot || !guests[other].active) continue;
        Net::OtherPlayerState state;
        state.slot = (uint8_t)other;
        state.avatar = guests[other].state;
        snapshot.others.push_back(state);
    }
    snapshot.zombies.clear();
    snapshot.origin = guestFigure.position; // зомбины байрлалыг зочноос см-ээр шахна
    horde.CollectStates(guestFigure.position, kCoopViewRadius, snapshot.zombies);
    {
        // Зочин хостыг холоос (150-300 м) харж байхад хостын эргэн тойрны зомбиуд: эс бөгөөс хост хоосон газар буудаж
        // буй мэт харагдана. origin-оос ±327 м-т багтах (шахалт) зомбиуд л, давхардуулахгүй.
        const float apart = HorizontalDistance(player.Position(), guestFigure.position);
        if (apart > kCoopViewRadius * 0.8f && apart < 300.0f)
        {
            std::vector<Net::ZombieState> nearHost;
            horde.CollectStates(player.Position(), 45.0f, nearHost);
            size_t added = 0;
            for (const Net::ZombieState& z : nearHost)
            {
                if (added >= 40 || HorizontalDistance(z.position, guestFigure.position) > 320.0f) continue;
                if (std::any_of(snapshot.zombies.begin(), snapshot.zombies.end(), [&](const Net::ZombieState& o) { return o.id == z.id; }))
                {
                    continue;
                }
                snapshot.zombies.push_back(z);
                ++added;
            }
        }
    }
    if ((snapshotCount & 1u) != 0)
    {
        // Хол (60 м-ээс цааш) амьд зомбиг хоёр snapshot тутам нэг удаа: сүлжээний ачаалал ~хоёр дахин бага
        snapshot.zombies.erase(std::remove_if(snapshot.zombies.begin(), snapshot.zombies.end(),
                                              [&](const Net::ZombieState& z) {
                                                  return (z.flags & Net::kZombieAlive) &&
                                                         HorizontalDistance(z.position, snapshot.origin) > 60.0f;
                                              }),
                               snapshot.zombies.end());
    }
    net.To(slot);
    net.SendSnapshot(snapshot);
    }
}

void Game::ObjectiveTexts(std::string& objective, std::string& detail) const
{
    objective.clear();
    detail.clear();
    const int focus = mission.FocusObjective();
    if (focus >= 0)
    {
        objective = TextFormat("%d / %d  %s", focus + 1, mission.ObjectiveCount(), mission.Stage().objectives[(size_t)focus].title);
        const std::string progressText = mission.ProgressText(focus);
        const int meters = (int)mission.DistanceTo(focus, player.Position());
        detail = progressText.empty() ? TextFormat("%d м", meters) : TextFormat("%s    %d м", progressText.c_str(), meters);
    }
    else if (!mission.QuotaMet())
    {
        objective = "Үлдсэн зомбийг устга";
    }
}

void Game::DrawCoopOverlay() const
{
    const int width = ViewWidth();
    if (battleActive || hostGone)
    {
        // Тулаан: хоёр багийн амьд үндсэн дайчид
        int own = 0, enemy = 0;
        if (!coopGuest)
        {
            for (int team = 0; team <= Net::kMaxGuests; ++team)
            {
                (team == OwnTeam() ? own : enemy) += TeamStanding(team);
            }
        }
        else
        {
            own = player.IsAlive() ? 1 : 0;
            ForEachOtherPlayer([&](const RemoteFigure& figure, const std::string&, int who) {
                if (!figure.alive || (who == 0 && hostGone)) return;
                (IsEnemy(who) || hostGone ? enemy : own) += 1;
            });
            for (size_t i = 0; i < hostSoldiers.size() && i < hostSoldierSide.size(); ++i)
            {
                if (!hostSoldiers[i].alive) continue;
                if (hostSoldierSide[i] == 2 || hostSoldierSide[i] == 5) ++own;
                if (hostSoldierSide[i] == 1) ++enemy;
            }
        }
        const char* text = hostGone ? "ТУЛААН · хост гарлаа, ялалт баталгаажиж байна"
                                    : TextFormat("ТУЛААН  ·  Танай баг %d  ·  Дайсан %d%s", own, enemy, autopilot ? "  ·  AI" : "");
        const int textWidth = Ui::MeasureBold(text, 15);
        const Rectangle chip = { (float)(width - textWidth - 32) / 2.0f, 54.0f, (float)textWidth + 32.0f, 30.0f };
        Ui::Fill(chip, Fade({ 60, 14, 12, 255 }, 0.85f));
        Ui::Stroke(chip, 1.5f, Fade(Ui::kDanger, 0.8f));
        Ui::TextBold(text, (int)chip.x + 16, (int)chip.y + 6, 15, Ui::kText);
    }
    // Хост: нэгдэх хүсэлт
    if (joinRequestPending && !coopGuest)
    {
        const char* line = TextFormat("%s тантай хамт тоглохыг хүсэж байна", joinRequester.c_str());
        const int textWidth = Ui::MeasureBold(line, 20);
        const int cardWidth = std::max(460, textWidth + 60);
        const Rectangle card = { (float)(width - cardWidth) / 2.0f, 70.0f, (float)cardWidth, InTouchMode() ? 70.0f : 110.0f };
        Ui::PanelAccent(card, Ui::kInfo, { 12, 18, 28, 235 });
        Ui::TextBold(line, (int)card.x + 30, (int)card.y + 16, 20, Ui::kText);
        if (!InTouchMode())
        {
            int x = (int)card.x + 30;
            const int y = (int)card.y + 62;
            x += Ui::KeyBadge("Y", x, y, 16, Ui::kGood) + 8;
            Ui::TextBold("ЗӨВШӨӨРӨХ", x, y + 3, 17, Ui::kGood);
            x += Ui::MeasureBold("ЗӨВШӨӨРӨХ", 17) + 40;
            x += Ui::KeyBadge("N", x, y, 16, Ui::kDanger) + 8;
            Ui::TextBold("ТАТГАЛЗАХ", x, y + 3, 17, Ui::kDanger);
        }
    }

    // Хост найздаа хэлэх өрөөний код (зочин нэгдтэл). Хөтөч дээр сервертэй холбогдоогүй бол шалтгааныг харуулна
    // (компьютер, утсанд дотоод сүлжээгээр тоглож болох тул сервер хүрэхгүйг харуулахгүй).
    const bool openRoom = Account::CurrentRoomRole() == Account::RoomRole::Host;
    const bool webHosting = net.UsesRoomCodes() && !coopGuest && state == GameState::Playing && !openRoom;
    if (openRoom && !coopGuest && state == GameState::Playing && !net.Connected())
    {
        // Найзын код (үргэлж), нээлттэй (тулаан) эсэх: Gold хүрэлцээгүй бол шалтгаан
        const char* label = "НАЙЗЫН КОД";
        const char* code = Account::RoomCode().c_str();
        const char* note = Account::RoomPvp()                ? "·  нээлттэй өрөө: өөр тоглогч орж ирж магадгүй"
                           : !Account::RoomPvpNote().empty() ? TextFormat("·  тулаангүй: %s", Account::RoomPvpNote().c_str())
                                                             : TextFormat("·  тулаанд %d Gold хэрэгтэй (танд %d)", Account::RoomEntry(),
                                                                          Account::GoldAvailable());
        const int labelWidth = Ui::Measure(label, 13), codeWidth = Ui::MeasureBold(code, 20), noteWidth = Ui::Measure(note, 13);
        const int chipWidth = labelWidth + codeWidth + noteWidth + 48;
        // (урт зорилтын хүрээнд давхцахгүй: шаардлагатай бол баруун тийш)
        const Rectangle chip = { std::max((float)(width - chipWidth) / 2.0f, HudObjectiveCardRight() + 8.0f), 54.0f, (float)chipWidth, 30.0f };
        Ui::Fill(chip, Fade({ 12, 18, 28, 255 }, 0.78f));
        Ui::Text(label, (int)chip.x + 14, (int)chip.y + 9, 13, Ui::kTextDim);
        Ui::TextBold(code, (int)chip.x + 22 + labelWidth, (int)chip.y + 4, 20, Ui::kGood);
        Ui::Text(note, (int)chip.x + 34 + labelWidth + codeWidth, (int)chip.y + 9, 13, Account::RoomPvp() ? Ui::kAccent : Ui::kTextDim);
    }
    if (webHosting && net.RoomCode() == 0 && !net.HasLan())
    {
        const char* text = net.GetRole() == Net::Role::Host ? "ХАМТ ТОГЛОХ: сервертэй холбогдож байна..."
                                                             : "ХАМТ ТОГЛОХ: сервертэй холбогдож чадсангүй, дахин оролдож байна";
        const int textWidth = Ui::Measure(text, 13);
        const Rectangle chip = { (float)(width - textWidth - 28) / 2.0f, 54.0f, (float)textWidth + 28.0f, 26.0f };
        Ui::Fill(chip, Fade({ 12, 18, 28, 255 }, 0.78f));
        Ui::Text(text, (int)chip.x + 14, (int)chip.y + 6, 13, net.GetRole() == Net::Role::Host ? Ui::kTextDim : Ui::kAccent);
    }
    else if (webHosting && net.GetRole() == Net::Role::Host && !net.Connected() && !joinRequestPending)
    {
        const char* label = "ХАМТ ТОГЛОХ КОД";
        const std::string codeText = std::to_string(net.RoomCode());
        const char* code = codeText.c_str();
        const int labelWidth = Ui::Measure(label, 13), codeWidth = Ui::MeasureBold(code, 20);
        const int chipWidth = labelWidth + codeWidth + 36;
        // (урт зорилтын хүрээнд давхцахгүй: шаардлагатай бол баруун тийш)
        const Rectangle chip = { std::max((float)(width - chipWidth) / 2.0f, HudObjectiveCardRight() + 8.0f), 54.0f, (float)chipWidth, 30.0f };
        Ui::Fill(chip, Fade({ 12, 18, 28, 255 }, 0.78f));
        Ui::Text(label, (int)chip.x + 14, (int)chip.y + 9, 13, Ui::kTextDim);
        Ui::TextBold(code, (int)chip.x + 22 + labelWidth, (int)chip.y + 4, 20, Ui::kInfo);
    }

    // Тулаан: дайсны багийн дайчдын амь (хяналтын дэлгэцийн баруун талд, өөрийн багийн жагсаалтын доор). Нөгөө
    // тоглогчийн нэрийг толгой дээр нь харуулахаа больсон.
    if (battleActive && state == GameState::Playing)
    {
        struct Row
        {
            std::string name;
            float health, healthMax;
            bool alive;
        };
        std::vector<Row> rows;
        if (!coopGuest)
        {
            for (int slot = 0; slot < Net::kMaxGuests; ++slot)
            {
                const GuestPeer& peer = guests[slot];
                if (!peer.active || !IsEnemy(slot + 1)) continue;
                rows.push_back({ peer.name.empty() ? std::string("Зочин") : peer.name, peer.health,
                                 std::max(peer.figure.healthMax, peer.health), peer.figure.alive });
            }
            for (const Soldier& soldier : squad.All())
            {
                if (skirmish || !soldier.guestTeam || soldier.member < 0) continue; // (олуулаа: тоглогчид л, багтахгүй)
                rows.push_back({ TeamMemberName(soldier.member), soldier.alive ? soldier.health : 0.0f, soldier.maxHealth, soldier.alive });
            }
        }
        else
        {
            ForEachOtherPlayer([&](const RemoteFigure& figure, const std::string& name, int who) {
                if (!IsEnemy(who) && !hostGone) return;
                rows.push_back({ name.empty() ? std::string(who == 0 ? "Хост" : "Зочин") : name, figure.health, figure.healthMax,
                                 figure.alive && !(who == 0 && hostGone) });
            });
            for (size_t i = 0; i < hostSoldiers.size() && i < hostSoldierSide.size(); ++i)
            {
                if (skirmish || hostSoldierSide[i] != 1) continue; // хостын багийн үндсэн дайчид
                const RemoteFigure& s = hostSoldiers[i];
                rows.push_back({ TeamMemberName(s.member), s.alive ? s.health : 0.0f, s.healthMax, s.alive });
            }
        }
        // Дэлгэцийн дээд голд, "ТУЛААН" мөрийн доор нэг эгнээ (утасны товчнууд баруун, зүүн талд байдаг)
        const float cellW = 156.0f, gap = 8.0f, cellH = 40.0f;
        const float total = cellW * (float)rows.size() + gap * (float)(rows.size() > 0 ? rows.size() - 1 : 0);
        float x = ((float)width - total) * 0.5f;
        const float y = 90.0f;
        for (const Row& row : rows)
        {
            const Rectangle cell = { x, y, cellW, cellH };
            Ui::Fill(cell, Fade({ 40, 10, 10, 255 }, 0.82f));
            Ui::Stroke(cell, 1.2f, Fade(Ui::kDanger, row.alive ? 0.8f : 0.3f));
            const float ratio = row.alive && row.healthMax > 0.0f ? std::clamp(row.health / row.healthMax, 0.0f, 1.0f) : 0.0f;
            Ui::Text(row.name.c_str(), (int)cell.x + 10, (int)cell.y + 5, 13, row.alive ? Ui::kText : Ui::kTextDim);
            const char* value = row.alive ? TextFormat("%d", (int)std::lround(row.health)) : "унасан";
            Ui::TextBold(value, (int)(cell.x + cell.width) - 10 - Ui::MeasureBold(value, 13), (int)cell.y + 5, 13,
                         row.alive ? Ui::kDanger : Ui::kTextDim);
            Ui::Bar({ cell.x + 10.0f, cell.y + 26.0f, cell.width - 20.0f, 6.0f }, ratio,
                    ratio > 0.35f ? Ui::kDanger : Color{ 255, 150, 60, 255 });
            x += cellW + gap;
        }
    }

    if (coopGuest && !player.IsAlive())
    {
        const char* text = battleActive ? "Та унасан — тулаан дуусмагц амилна"
                                        : TextFormat("Та унасан — %d сек дараа хостын дэргэд амилна",
                                                     (int)std::ceil(kGuestRespawnTime - guestRespawnTimer));
        const int w = Ui::MeasureBold(text, 22);
        Ui::Panel({ (float)(width - w) / 2.0f - 20.0f, 200.0f, (float)w + 40.0f, 48.0f });
        Ui::TextBold(text, (width - w) / 2, 212, 22, Ui::kDanger);
    }
}

// Газрын зургийн дэлгэц: ойролцоох тоглолтууд, нэгдэх товч
void Game::UpdateCoopMap()
{
    if (!net.Available()) return;
    const std::vector<Net::FoundGame>& found = net.Found();
    const bool click = InMousePressed(MOUSE_BUTTON_LEFT);
    const Vector2 pointer = InPointer();
    if (!waitingForReply && !codeEntryOpen && click && CheckCollisionPointRec(pointer, ResumeButtonRect()))
    {
        // Хуудсыг refresh хийсний дараа: өмнөх хамтын тоглолт руу ижил тасалбараар буцна
        const std::string ticket = CoopResumeTicket();
        if (!ticket.empty())
        {
            TraceLog(LOG_INFO, "STEP: coop_resume");
            resumingCoop = true;
            net.SetName(PlayerName());
            net.SetJoinCoop(true);
            net.RequestJoinTicket(ticket);
            waitingForReply = true;
            waitTimer = 30.0f;
            coopStatus = "Өмнөх тоглолт руу буцаж байна...";
            return;
        }
    }
    if (Account::TakeJoinedRoom())
    {
        // Сервер өрөөг сонгож тасалбар өглөө: хостод шууд нэгдэнэ (хост асуулгүй хүлээн авна). Зочин онцгой
        // дүрийн төлбөр төлөөгүй тул энгийн дүрээр орно.
        if (Account::PremiumSkin(progress.leaderSkin))
        {
            progress.leaderSkin = 0;
            Save();
        }
        net.SetName(PlayerName());
        net.SetJoinCoop(Account::RoomCoop()); // найзын кодоор: хамт тоглолт (хост тулаан эхлүүлэхгүй)
        net.RequestJoinTicket(Account::RoomTicket());
        waitingForReply = true;
        waitTimer = 30.0f;
        coopStatus.clear();
        return;
    }
    if (Account::ServerShop() && !waitingForReply)
    {
        // Данстай: найзын кодоор хамт (үнэгүй), эсвэл нээлттэй өрөөнд тулаан (Gold-ийн дүрмийг сервер шалгана)
        std::string note;
        if (Account::TakeSearchNote(note)) coopStatus = note;
        if ((click && CheckCollisionPointRec(pointer, FriendButtonRect())) || InKeyPressed(KEY_K))
        {
            if (Account::SearchingRoom()) Account::CancelRoomSearch();
            OpenCodeEntry();
            return;
        }
        if ((click && CheckCollisionPointRec(pointer, CodeButtonRect())) || InKeyPressed(KEY_J))
        {
            if (Account::SearchingRoom()) Account::CancelRoomSearch();
            else if (Account::GoldAvailable() >= Account::RoomEntry()) OpenRoomBrowser(); // өрөөнүүдээс сонгоно
            else coopStatus = TextFormat("Тулаанд %d Gold хэрэгтэй (танд %d). Найзтайгаа кодоор үнэгүй тоглоорой",
                                         Account::RoomEntry(), Account::GoldAvailable());
        }
        return;
    }
    if (waitingForReply)
    {
        if ((click && CheckCollisionPointRec(pointer, CoopButtonRect(0))) || InKeyPressed(KEY_J))
        {
            TraceLog(LOG_INFO, "STEP: join_failed cancelled: the player stopped waiting");
            LeaveCoop();
            coopStatus = "Цуцаллаа";
        }
        return;
    }
    if (options.joinCode > 0 && net.UsesRoomCodes())
    {
        // Туршилт: кодын цонхоор оруулсан мэт шууд нэгдэнэ (нэг удаа)
        codeEntry = std::to_string(options.joinCode);
        options.joinCode = 0;
        codeEntryOpen = true;
        ForceCodeSubmit();
        return;
    }
    // Интернэт: найзынхаа өрөөний кодыг оруулж нэгдэнэ (J нь дотоод сүлжээнд олдсон тоглолтгүй үед).
    if (net.UsesRoomCodes() &&
        ((click && CheckCollisionPointRec(pointer, CodeButtonRect())) || (InKeyPressed(KEY_J) && found.empty())))
    {
        OpenCodeEntry();
        return;
    }
    if (!net.HasLan()) return;
    const bool autoJoin = options.screenshotPath && options.coopTest; // туршилт: олдсон тоглолт руу шууд нэгдэнэ
    const int lanRows = net.UsesRoomCodes() ? 1 : 2; // доод мөрөнд "КОДООР НЭГДЭХ"
    for (int i = 0; i < (int)found.size() && i < lanRows; ++i)
    {
        if ((click && CheckCollisionPointRec(pointer, CoopButtonRect(i))) || (i == 0 && (InKeyPressed(KEY_J) || autoJoin)))
        {
            net.SetName(PlayerName());
            net.RequestJoin(found[(size_t)i]);
            waitingForReply = true;
            waitTimer = 30.0f;
            coopStatus.clear();
            return;
        }
    }
}

Rectangle Game::CoopButtonRect(int row) const
{
    // Дотоод сүлжээнд олдсон тоглолтуудын "НЭГДЭХ" (0 нь хүлээж байхад "ЦУЦЛАХ")
    return { 790.0f + MapScreenShift(), 634.0f + 30.0f * (float)row, 120.0f, 26.0f };
}

Rectangle Game::CodeButtonRect() const
{
    // Дотоод сүлжээтэй бол доод мөрөнд, хөтөч дээр дээд мөрөнд. Данстай: доод мөрөнд "ТУЛААН ХАЙХ"
    return { 750.0f + MapScreenShift(), net.HasLan() || Account::ServerShop() ? 664.0f : 634.0f, 160.0f, 26.0f };
}

Rectangle Game::FriendButtonRect() const
{
    // Данстай: дээд мөрөнд найзын кодоор нэгдэх
    return { 750.0f + MapScreenShift(), 634.0f, 160.0f, 26.0f };
}

void Game::OpenCodeEntry()
{
    codeEntryOpen = true;
    codeEntry.clear();
    coopStatus.clear();
}

Rectangle Game::CodeKeyRect(int key) const
{
    // 3 x 4 тоон товчлуур: 1 2 3 / 4 5 6 / 7 8 9 / ← 0 OK
    const float size = 64.0f, gap = 10.0f;
    const float left = (float)ViewWidth() * 0.5f - (size * 3.0f + gap * 2.0f) * 0.5f;
    const float top = (float)ViewHeight() * 0.5f - 120.0f;
    return { left + (float)(key % 3) * (size + gap), top + (float)(key / 3) * (size + gap), size, size };
}

namespace
{
    // Кодын цонхны хүрээ: товчлуурууд дээр гарчиг, цифрийн нүднүүд
    Rectangle CodePanel(Rectangle first, Rectangle last)
    {
        return { first.x - 40.0f, first.y - 110.0f, last.x + last.width - first.x + 80.0f, last.y + last.height - first.y + 150.0f };
    }
}

void Game::UpdateCodeEntry()
{
    auto addDigit = [&](int digit) {
        if ((int)codeEntry.size() < CodeLength()) codeEntry.push_back((char)('0' + digit));
    };
    bool submit = InKeyPressed(KEY_ENTER) || InKeyPressed(KEY_KP_ENTER);
    for (int d = 0; d <= 9; ++d)
    {
        if (InKeyPressed(KEY_ZERO + d) || InKeyPressed(KEY_KP_0 + d)) addDigit(d);
    }
    if (InKeyPressed(KEY_BACKSPACE) && !codeEntry.empty()) codeEntry.pop_back();
    if (InMousePressed(MOUSE_BUTTON_LEFT))
    {
        const Vector2 pointer = InPointer();
        for (int key = 0; key < 12; ++key)
        {
            if (!CheckCollisionPointRec(pointer, CodeKeyRect(key))) continue;
            if (key < 9) addDigit(key + 1);
            else if (key == 9 && !codeEntry.empty()) codeEntry.pop_back();
            else if (key == 10) addDigit(0);
            else if (key == 11) submit = true;
        }
        // Цонхны гадна товшвол хаана
        if (!CheckCollisionPointRec(pointer, CodePanel(CodeKeyRect(0), CodeKeyRect(11)))) codeEntryOpen = false;
    }
    if (!submit || !codeEntryOpen) return;
    ForceCodeSubmit();
}

int Game::CodeLength() const
{
    return Account::ServerShop() ? 6 : 4; // сервер 6 оронтой найзын код өгнө (4 оронтойг таах амархан байсан)
}

void Game::ForceCodeSubmit()
{
    if ((int)codeEntry.size() != CodeLength())
    {
        coopStatus = TextFormat("Код %d оронтой байна", CodeLength());
        return;
    }
    if (Account::ServerShop())
    {
        // Данстай: сервер кодоор найзын өрөөг олж тасалбар өгнө (UpdateCoopMap: TakeJoinedRoom)
        codeEntryOpen = false;
        coopStatus = "Найзын өрөөг хайж байна...";
        Account::JoinCoop(codeEntry);
        return;
    }
    net.SetJoinCoop(false);
    Net::FoundGame room;
    room.name = "Өрөө " + codeEntry;
    room.address = (uint32_t)std::atoi(codeEntry.c_str());
    room.relay = true;
    codeEntryOpen = false;
    net.SetName(PlayerName());
    net.RequestJoin(room);
    waitingForReply = true;
    waitTimer = 30.0f;
    coopStatus.clear();
}

void Game::DrawCodeEntry() const
{
    const Rectangle panel = CodePanel(CodeKeyRect(0), CodeKeyRect(11));
    Ui::Backdrop(0.55f);
    Ui::PanelAccent(panel, Ui::kInfo, { 20, 30, 43, 240 });
    const char* title = "НАЙЗЫН ӨРӨӨНИЙ КОД";
    Ui::TextBold(title, (int)(panel.x + (panel.width - (float)Ui::MeasureBold(title, 17)) / 2.0f), (int)panel.y + 16, 17, Ui::kInfo);
    // Цифрийн нүд (данстай: 6, relay-ийн хуучин код: 4)
    const int digits = CodeLength();
    const float box = digits > 4 ? 38.0f : 44.0f, boxGap = digits > 4 ? 7.0f : 10.0f;
    const float boxLeft = panel.x + (panel.width - (box * (float)digits + boxGap * (float)(digits - 1))) / 2.0f;
    for (int i = 0; i < digits; ++i)
    {
        const Rectangle cell = { boxLeft + (float)i * (box + boxGap), panel.y + 48.0f, box, 48.0f };
        Ui::Fill(cell, { 255, 255, 255, 18 });
        Ui::Outline(cell, i == (int)codeEntry.size() ? Ui::kAccent : Color{ 255, 255, 255, 60 }, 1.5f, 6.0f);
        if (i < (int)codeEntry.size())
        {
            const char digit[2] = { codeEntry[(size_t)i], 0 };
            Ui::TextBold(digit, (int)(cell.x + (cell.width - (float)Ui::MeasureBold(digit, 28)) / 2.0f), (int)cell.y + 8, 28, Ui::kText);
        }
    }
    static const char* const labels[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "←", "0", "OK" };
    for (int key = 0; key < 12; ++key)
    {
        const Rectangle r = CodeKeyRect(key);
        const bool ok = key == 11;
        Ui::Fill(r, ok ? Fade(Ui::kInfo, (int)codeEntry.size() == digits ? 0.9f : 0.35f) : Color{ 255, 255, 255, 26 });
        Ui::TextBold(labels[key], (int)(r.x + (r.width - (float)Ui::MeasureBold(labels[key], 24)) / 2.0f), (int)(r.y + 18.0f), 24,
                     ok ? Color{ 10, 20, 30, 255 } : Ui::kText);
    }
    if (!coopStatus.empty())
    {
        Ui::Text(coopStatus.c_str(), (int)(panel.x + (panel.width - (float)Ui::Measure(coopStatus.c_str(), 13)) / 2.0f),
                 (int)(panel.y + panel.height) - 22, 13, Ui::kAccent);
    }
}

void Game::OpenRoomBrowser()
{
    roomBrowserOpen = true;
    roomBrowserJoining = false;
    roomBrowserScroll = 0;
    roomBrowserNote.clear();
    coopStatus.clear();
    Account::RequestRoomList();
    roomBrowserRefresh = GetTime() + 5.0;
}

Rectangle Game::RoomBrowserPanel() const
{
    const float w = std::min((float)ViewWidth() - 32.0f, 860.0f), h = std::min((float)ViewHeight() - 40.0f, 540.0f);
    return { ((float)ViewWidth() - w) * 0.5f, ((float)ViewHeight() - h) * 0.5f, w, h };
}

int Game::RoomBrowserRows() const
{
    return std::max(1, (int)((RoomBrowserPanel().height - 100.0f - 84.0f) / 48.0f));
}

Rectangle Game::RoomBrowserRow(int slot) const
{
    const Rectangle panel = RoomBrowserPanel();
    return { panel.x + 16.0f, panel.y + 96.0f + (float)slot * 48.0f, panel.width - 32.0f - 42.0f, 44.0f };
}

Rectangle Game::RoomBrowserJoin(int slot) const
{
    const Rectangle row = RoomBrowserRow(slot);
    return { row.x + row.width - 112.0f, row.y + 7.0f, 104.0f, 30.0f };
}

Rectangle Game::RoomBrowserButton(int i) const
{
    const Rectangle panel = RoomBrowserPanel();
    if (i >= 3)
    {
        // Гүйлгэх сум: мөрүүдийн баруун талд
        const Rectangle first = RoomBrowserRow(0), last = RoomBrowserRow(RoomBrowserRows() - 1);
        return { first.x + first.width + 6.0f, i == 3 ? first.y : last.y, 36.0f, 44.0f };
    }
    const float w = std::min(190.0f, (panel.width - 64.0f) / 3.0f), gap = 12.0f;
    const float left = panel.x + (panel.width - (w * 3.0f + gap * 2.0f)) * 0.5f;
    return { left + (float)i * (w + gap), panel.y + panel.height - 52.0f, w, 36.0f };
}

void Game::UpdateRoomBrowser()
{
    if (roomBrowserJoining)
    {
        if (Account::SearchingRoom()) return;
        roomBrowserJoining = false;
        std::string note;
        if (!Account::TakeSearchNote(note))
        {
            roomBrowserOpen = false; // орж чадлаа: UpdateCoopMap-ийн TakeJoinedRoom хостод холбоно
            return;
        }
        roomBrowserNote = note; // өрөө дүүрсэн г.м.: жагсаалтаа шинэчилнэ
        Account::RequestRoomList();
        roomBrowserRefresh = GetTime() + 5.0;
    }
    if (GetTime() >= roomBrowserRefresh)
    {
        Account::RequestRoomList(); // өрөөнүүд нээгдэж, дүүрэх тул 5 секунд тутам
        roomBrowserRefresh = GetTime() + 5.0;
    }
    const std::vector<Account::RoomListing>& rooms = Account::RoomList();
    const int rows = RoomBrowserRows();
    const int maxScroll = std::max(0, (int)rooms.size() - rows);
    const float wheel = InWheel();
    if (wheel != 0.0f) roomBrowserScroll += wheel > 0.0f ? -1 : 1;
    if (InKeyPressed(KEY_UP)) --roomBrowserScroll;
    if (InKeyPressed(KEY_DOWN)) ++roomBrowserScroll;
    if (InKeyPressed(KEY_R) || InKeyPressed(KEY_F5)) Account::RequestRoomList();
    const Vector2 pointer = InPointer();
    if (InMousePressed(MOUSE_BUTTON_LEFT))
    {
        if (CheckCollisionPointRec(pointer, RoomBrowserButton(3))) --roomBrowserScroll;
        if (CheckCollisionPointRec(pointer, RoomBrowserButton(4))) ++roomBrowserScroll;
        roomBrowserScroll = std::clamp(roomBrowserScroll, 0, maxScroll);
        if (CheckCollisionPointRec(pointer, RoomBrowserButton(0)))
        {
            roomBrowserNote.clear();
            Account::RequestRoomList();
            roomBrowserRefresh = GetTime() + 5.0;
        }
        else if (CheckCollisionPointRec(pointer, RoomBrowserButton(1)) && !roomBrowserJoining)
        {
            // Хуучин шиг: таарах сул өрөө олдтол 60 секунд хайна (газрын зургийн самбарт эргэдэг нум)
            roomBrowserOpen = false;
            coopStatus.clear();
            Account::JoinRoom();
            return;
        }
        else if (!roomBrowserJoining &&
                 (CheckCollisionPointRec(pointer, RoomBrowserButton(2)) || !CheckCollisionPointRec(pointer, RoomBrowserPanel())))
        {
            roomBrowserOpen = false;
            return;
        }
        for (int slot = 0; !roomBrowserJoining && slot < rows && roomBrowserScroll + slot < (int)rooms.size(); ++slot)
        {
            const Account::RoomListing& room = rooms[(size_t)(roomBrowserScroll + slot)];
            if (!room.joinable || !CheckCollisionPointRec(pointer, RoomBrowserJoin(slot))) continue;
            if (!Account::RoomListBlocked().empty())
            {
                roomBrowserNote = Account::RoomListBlocked(); // (сервер ч татгалзана)
                break;
            }
            if (Account::GoldAvailable() < Account::RoomEntry())
            {
                roomBrowserNote = TextFormat("Тулаанд %d Gold хэрэгтэй (танд %d)", Account::RoomEntry(), Account::GoldAvailable());
                break;
            }
            TraceLog(LOG_INFO, "STEP: room_browser_join %d", room.id);
            roomBrowserNote = room.host + "-ийн өрөөнд орж байна...";
            roomBrowserJoining = true;
            Account::JoinRoom(room.id);
            break;
        }
    }
    roomBrowserScroll = std::clamp(roomBrowserScroll, 0, maxScroll);
}

void Game::DrawRoomBrowser() const
{
    const Rectangle panel = RoomBrowserPanel();
    Ui::Backdrop(0.59f);
    Ui::PanelAccent(panel, Ui::kInfo, { 20, 30, 43, 245 });
    const std::vector<Account::RoomListing>& rooms = Account::RoomList();
    const int x = (int)panel.x, y = (int)panel.y;
    Ui::TextDisplay("ТУЛААНЫ ӨРӨӨНҮҮД", x + 20, y + 12, 22, Ui::kText, 0.06f);
    DrawRectangle(x + 20, y + 38, 40, 2, Ui::kInfo);
    {
        // Өөрийн цол, тулалдаж болох зэргийн хүрээ (сервертэй ижил: ±max(3, 15%))
        int stars = 0;
        const int rank = Account::Rank();
        const char* title = RankTitle(rank, stars);
        const int reach = std::max(3, (int)std::lround((float)rank * 0.15f));
        const char* info = TextFormat("Та: %s · %d-р зэрэг   ·   Тулалдах зэрэг: %d–%d   ·   Орох: 20 Gold · ялагдвал 50 Gold", title,
                                      rank, std::max(1, rank - reach), rank + reach);
        Ui::Text(info, x + 20, y + 42, 13, Ui::kTextDim);
    }
    // Багана: хост | цол | аймаг | ахиц | нээсэн | товч
    const Rectangle head = RoomBrowserRow(0);
    const float cHost = head.x + 12.0f, cRank = head.x + head.width * 0.25f, cProv = head.x + head.width * 0.47f,
                cDone = head.x + head.width * 0.62f, cAge = head.x + head.width * 0.75f;
    const int headY = (int)head.y - 20;
    Ui::Text("ХОСТ", (int)cHost, headY, 12, Ui::kTextDim);
    Ui::Text("ЦОЛ · ЗЭРЭГ", (int)cRank, headY, 12, Ui::kTextDim);
    Ui::Text("АЙМАГ", (int)cProv, headY, 12, Ui::kTextDim);
    Ui::Text("АХИЦ", (int)cDone, headY, 12, Ui::kTextDim);
    Ui::Text("НЭЭСЭН", (int)cAge, headY, 12, Ui::kTextDim);

    const int rows = RoomBrowserRows();
    const Vector2 pointer = InPointer();
    for (int slot = 0; slot < rows && roomBrowserScroll + slot < (int)rooms.size(); ++slot)
    {
        const Account::RoomListing& room = rooms[(size_t)(roomBrowserScroll + slot)];
        const Rectangle row = RoomBrowserRow(slot);
        const bool hover = CheckCollisionPointRec(pointer, row);
        Ui::Fill(row, { 255, 255, 255, (unsigned char)(hover ? 26 : (slot % 2 ? 10 : 16)) });
        const Color main = room.joinable ? Ui::kText : Ui::kTextDim;
        const int textY = (int)row.y + 13;
        std::string host = room.host;
        while (host.size() > 4 && Ui::MeasureBold(host.c_str(), 15) > (int)(cRank - cHost) - 16)
        {
            host.pop_back();
            while (!host.empty() && ((unsigned char)host.back() & 0xC0) == 0x80) host.pop_back(); // UTF-8 тэмдэгтээр
        }
        if (host.size() < room.host.size()) host += "..";
        Ui::TextBold(host.c_str(), (int)cHost, textY, 15, main);
        int stars = 0;
        const char* title = RankTitle(room.hostRank, stars);
        Ui::Text(TextFormat("%s · %d", title, room.hostRank), (int)cRank, textY + 1, 13, main);
        const char* province = room.province >= 0 && room.province < (int)Provinces().size() ? Provinces()[(size_t)room.province].name : "?";
        Ui::Text(province, (int)cProv, textY + 1, 13, main);
        Ui::Text(TextFormat("%d даалгавар", room.done), (int)cDone, textY + 1, 13, main);
        const int minutes = room.age / 60;
        Ui::Text(minutes >= 60 ? TextFormat("%d цаг", minutes / 60) : minutes > 0 ? TextFormat("%d мин", minutes) : "дөнгөж",
                 (int)cAge, textY + 1, 13, Ui::kTextDim);
        const Rectangle join = RoomBrowserJoin(slot);
        if (room.joinable)
        {
            const float alpha = roomBrowserJoining || !Account::RoomListBlocked().empty() ? 0.35f : CheckCollisionPointRec(pointer, join) ? 1.0f : 0.85f;
            Ui::Fill(join, Fade(Ui::kInfo, alpha));
            Ui::TextBold("ОРОХ", (int)(join.x + (join.width - (float)Ui::MeasureBold("ОРОХ", 14)) / 2.0f), (int)join.y + 7, 14,
                         { 10, 20, 30, 255 });
        }
        else
        {
            // Орж болохгүй: шалтгаан (зэрэг зөрүүтэй, хувилбар өөр)
            const int w = Ui::Measure(room.reason.c_str(), 12);
            Ui::Text(room.reason.c_str(), (int)(join.x + join.width) - w, (int)join.y + 8, 12, Ui::kDanger);
        }
    }
    if (rooms.empty())
    {
        const char* empty = Account::RoomListTime() <= 0.0 && Account::RoomListLoading()
                                ? "Жагсаалтыг татаж байна..."
                                : "Одоогоор нээлттэй тулааны өрөө алга. Шинэчилж үзээрэй, эсвэл АВТОМАТ ХАЙЛТ хийгээрэй";
        Ui::Text(empty, (int)(panel.x + (panel.width - (float)Ui::Measure(empty, 15)) / 2.0f), (int)head.y + 60, 15, Ui::kTextDim);
    }
    if ((int)rooms.size() > rows)
    {
        // Гүйлгэх сум (утсан дээр хуруугаар дарна)
        for (int i = 3; i <= 4; ++i)
        {
            const Rectangle r = RoomBrowserButton(i);
            const bool active = i == 3 ? roomBrowserScroll > 0 : roomBrowserScroll < (int)rooms.size() - rows;
            Ui::Fill(r, { 255, 255, 255, (unsigned char)(active ? 34 : 12) });
            const Vector2 c = { r.x + r.width * 0.5f, r.y + r.height * 0.5f };
            const Color tint = active ? Ui::kText : Ui::kTextDim;
            if (i == 3) DrawTriangle({ c.x, c.y - 7.0f }, { c.x - 8.0f, c.y + 6.0f }, { c.x + 8.0f, c.y + 6.0f }, tint);
            else DrawTriangle({ c.x - 8.0f, c.y - 6.0f }, { c.x, c.y + 7.0f }, { c.x + 8.0f, c.y - 6.0f }, tint);
        }
        const char* range = TextFormat("%d–%d / %d", roomBrowserScroll + 1, std::min((int)rooms.size(), roomBrowserScroll + rows),
                                       (int)rooms.size());
        Ui::Text(range, (int)(panel.x + panel.width) - 20 - Ui::Measure(range, 12), y + 18, 12, Ui::kTextDim);
    }
    // Мэдээ: орж байна, өрөө дүүрсэн, холбогдож чадсангүй
    const std::string& note = !roomBrowserNote.empty()             ? roomBrowserNote
                              : !Account::RoomListBlocked().empty() ? Account::RoomListBlocked()
                                                                    : Account::RoomListNote();
    if (!note.empty())
    {
        Ui::Text(note.c_str(), (int)(panel.x + (panel.width - (float)Ui::Measure(note.c_str(), 13)) / 2.0f),
                 (int)(panel.y + panel.height) - 76, 13, Ui::kAccent);
    }
    static const char* const labels[3] = { "ШИНЭЧЛЭХ", "АВТОМАТ ХАЙЛТ", "ХААХ" };
    for (int i = 0; i < 3; ++i)
    {
        const Rectangle r = RoomBrowserButton(i);
        const bool dim = (i == 0 && Account::RoomListLoading()) || (i > 0 && roomBrowserJoining);
        const Color fill = i == 0 ? Ui::kInfo : i == 1 ? Ui::kGood : Color{ 255, 255, 255, 40 };
        Ui::Fill(r, i == 2 ? fill : Fade(fill, dim ? 0.45f : 0.85f));
        Ui::TextBold(labels[i], (int)(r.x + (r.width - (float)Ui::MeasureBold(labels[i], 14)) / 2.0f), (int)r.y + 10, 14,
                     i == 2 ? Ui::kText : Color{ 10, 20, 30, 255 });
    }
}

void Game::DrawCoopMap() const
{
    if (!net.Available()) return;
    if (!waitingForReply && !CoopResumeTicket().empty())
    {
        // Хуудсыг refresh хийсэн: өмнөх хамтын тоглолт руу буцах
        const Rectangle button = ResumeButtonRect();
        Ui::Fill(button, Fade(Ui::kGood, 0.9f));
        const char* label = "ДАХИН ХОЛБОГДОХ — хамтын тоглолт руугаа буцах";
        Ui::TextBold(label, (int)(button.x + (button.width - (float)Ui::MeasureBold(label, 15)) / 2.0f), (int)button.y + 8, 15,
                     { 10, 20, 30, 255 });
    }
    const Rectangle panel = { 430.0f + MapScreenShift(), 598.0f, 500.0f, 114.0f };
    Ui::PanelAccent(panel, Ui::kInfo, { 20, 30, 43, 205 });
    Ui::Outline(panel, { 96, 196, 236, 70 }, 1.0f, 10.0f);
    const char* title = Account::ServerShop()                ? "ХАМТ ТОГЛОХ · ТУЛААН  (интернэт)"
                        : net.HasLan() && net.UsesRoomCodes() ? "ХАМТ ТОГЛОХ  (сүлжээ, интернэт)"
                        : net.UsesRoomCodes()                ? "ХАМТ ТОГЛОХ  (интернэт)"
                                                             : "ХАМТ ТОГЛОХ  (дотоод сүлжээ)";
    Ui::TextBold(title, (int)panel.x + 18, (int)panel.y + 8, 15, Ui::kInfo);
    const std::string self = PlayerName();
    Ui::Text(self.c_str(), (int)(panel.x + panel.width) - 16 - Ui::Measure(self.c_str(), 13), (int)panel.y + 10, 13,
             Ui::kTextDim);

    const std::vector<Net::FoundGame>& found = net.Found();
    if (Account::ServerShop() && !waitingForReply)
    {
        // 1-р мөр: найзын кодоор хамт (үнэгүй). 2-р мөр: өөр тоглогчийн нээлттэй өрөөнд тулаан (Gold хэрэгтэй).
        const bool enough = Account::GoldAvailable() >= Account::RoomEntry();
        const bool searching = Account::SearchingRoom();
        Ui::Text("Найзтайгаа: кодоор нь нэгдэж хамт давна", (int)panel.x + 18, 632, 15, Ui::kText);
        Ui::Text(TextFormat("Үнэгүй · хамт давбал хүн бүр %d Gold", Account::CoopReward()), (int)panel.x + 18, 650, 12, Ui::kTextDim);
        {
            const Rectangle friendButton = FriendButtonRect();
            Ui::Fill(friendButton, Fade(Ui::kGood, 0.85f));
            const char* friendLabel = "КОДООР НЭГДЭХ";
            Ui::TextBold(friendLabel, (int)(friendButton.x + (friendButton.width - (float)Ui::MeasureBold(friendLabel, 13)) / 2.0f),
                         (int)friendButton.y + 5, 13, { 10, 20, 30, 255 });
        }
        if (searching)
        {
            // Сул өрөө хайж байна: эргэдэг нум
            const float spin = (float)GetTime() * 300.0f;
            const Vector2 spinner = { panel.x + 30.0f, 677.0f };
            DrawRing(spinner, 8.0f, 11.0f, 0.0f, 360.0f, 24, { 255, 255, 255, 30 });
            DrawRing(spinner, 8.0f, 11.0f, spin, spin + 100.0f, 12, Ui::kInfo);
            const float dots = std::fmod((float)GetTime(), 1.5f);
            Ui::Text(TextFormat("Тулаанд өрөө хайж байна%s", dots < 0.5f ? "." : dots < 1.0f ? ".." : "..."), (int)panel.x + 52, 668, 15,
                     Ui::kText);
        }
        else
        {
            Ui::Text("Тулаан: нээлттэй өрөөнүүдээс сонгож орно", (int)panel.x + 18, 666, 15, Ui::kText);
            Ui::Text(enough ? "Орох: 20 Gold · ялагдвал 50 Gold"
                            : TextFormat("Тулаанд %d Gold хэрэгтэй (танд %d)", Account::RoomEntry(), Account::GoldAvailable()),
                     (int)panel.x + 18, 684, 12, enough ? Ui::kTextDim : Ui::kDanger);
        }
        const Rectangle button = CodeButtonRect();
        const char* label = searching ? "ЦУЦЛАХ" : "ТУЛААН ХАЙХ";
        Ui::Fill(button, Fade(searching ? Ui::kDanger : enough ? Ui::kInfo : Ui::kTextDim, 0.85f));
        Ui::TextBold(label, (int)(button.x + (button.width - (float)Ui::MeasureBold(label, 13)) / 2.0f), (int)button.y + 5, 13,
                     { 10, 20, 30, 255 });
        if (!coopStatus.empty() && !codeEntryOpen)
        {
            Ui::Text(coopStatus.c_str(), (int)panel.x + 18, (int)(panel.y + panel.height) + 4, 13, Ui::kAccent);
        }
        return;
    }
    if (waitingForReply)
    {
        Ui::Text("Хүсэлт илгээлээ, хариу хүлээж байна...", (int)panel.x + 18, 638, 15, Ui::kText);
        const Rectangle button = CoopButtonRect(0);
        Ui::Fill(button, Fade(Ui::kDanger, 0.8f));
        Ui::TextBold("ЦУЦЛАХ", (int)(button.x + (button.width - (float)Ui::MeasureBold("ЦУЦЛАХ", 13)) / 2.0f), (int)button.y + 5, 13,
                     Ui::kText);
    }
    else if (!net.HasLan())
    {
        // Хөтөч: зөвхөн интернэт
        Ui::Text("Найзынхаа өрөөний кодоор нэгдэнэ", (int)panel.x + 18, 636, 15, Ui::kText);
        Ui::Text("Нөгөө хүн аймгаа эхлүүлэхэд код нь гарна", (int)panel.x + 18, 660, 13, Ui::kTextDim);
    }
    else
    {
        const bool withCode = net.UsesRoomCodes();
        if (found.empty())
        {
            // Хайж байгааг илтгэх эргэдэг нум
            const float spin = (float)GetTime() * 300.0f;
            const Vector2 spinner = { panel.x + 30.0f, 655.0f };
            DrawRing(spinner, 8.0f, 11.0f, 0.0f, 360.0f, 24, { 255, 255, 255, 30 });
            DrawRing(spinner, 8.0f, 11.0f, spin, spin + 100.0f, 12, Ui::kInfo);
            const float dots = std::fmod((float)GetTime(), 1.5f);
            Ui::Text(TextFormat("Ойролцоо тоглож буй хүн хайж байна%s", dots < 0.5f ? "." : dots < 1.0f ? ".." : "..."),
                     (int)panel.x + 52, 636, 15, Ui::kText);
            if (!withCode) Ui::Text("Нөгөө хүн аймгаа эхлүүлсэн, нэг сүлжээнд байх ёстой", (int)panel.x + 52, 660, 13, Ui::kTextDim);
        }
        if (withCode) Ui::Text("Интернэтээр: найзын кодоор", (int)panel.x + 18, 668, 15, Ui::kTextDim);
        for (int i = 0; i < (int)found.size() && i < (withCode ? 1 : 2); ++i)
        {
            const Net::FoundGame& game = found[(size_t)i];
            const int y = 636 + 30 * i;
            const char* province = game.province >= 0 && game.province < (int)Provinces().size() ? Provinces()[(size_t)game.province].name : "?";
            Ui::Text(TextFormat("%s  —  %s", game.name.c_str(), province), (int)panel.x + 18, y + 2, 15, Ui::kText);
            const Rectangle button = CoopButtonRect(i);
            Ui::Fill(button, Fade(Ui::kInfo, 0.85f));
            Ui::TextBold("НЭГДЭХ", (int)(button.x + (button.width - (float)Ui::MeasureBold("НЭГДЭХ", 13)) / 2.0f), (int)button.y + 5, 13,
                         { 10, 20, 30, 255 });
        }
    }
    if (!waitingForReply && net.UsesRoomCodes())
    {
        const Rectangle button = CodeButtonRect();
        Ui::Fill(button, Fade(Ui::kInfo, 0.85f));
        Ui::TextBold("КОДООР НЭГДЭХ", (int)(button.x + (button.width - (float)Ui::MeasureBold("КОДООР НЭГДЭХ", 13)) / 2.0f),
                     (int)button.y + 5, 13, { 10, 20, 30, 255 });
    }
    if (!coopStatus.empty() && !codeEntryOpen)
    {
        Ui::Text(coopStatus.c_str(), (int)panel.x + 18, (int)(panel.y + panel.height) - 22, 13, Ui::kAccent);
    }
}

#if defined(__ANDROID__) || defined(ZM_IOS)
// raylib 5.5 нь OpenGL ES 3.0 горимд glDrawBuffersEXT-ийг дууддаг боловч ES 3.0-ийн санд энэ нь
// glDrawBuffers нэртэй байдаг: холбоосын алдаанаас сэргийлж дамжуулагч функц өгнө.
#include <GLES3/gl3.h>
extern "C" void glDrawBuffersEXT(GLsizei count, const GLenum* buffers)
{
    glDrawBuffers(count, buffers);
}
#endif

// ---------------------------------------------------------------- Тулааны мэдээ (killfeed)

void Game::UpdateShrinkZone(float dt)
{
    if (!battleActive || !net.Connected())
    {
        shrinkZone.active = false;
        return;
    }
    if (!shrinkZone.active)
    {
        if (coopGuest) return; // (зочин хостоос авна)
        // Зочны багийн байрлал ирсний дараа (эхний төлөв), хамгаалалтын хугацааны төгсгөлд
        if (battleGrace > 2.0f || (!skirmish && (!BattleGuest().teamSpawned || !BattleGuest().figure.alive))) return;
        // Бүх тоглогчийн дунд, бүгдийг нь багтаана
        Vector3 middle = player.Position();
        int players = 1;
        for (const GuestPeer& peer : guests)
        {
            if (!peer.active) continue;
            middle = Vector3Add(middle, peer.figure.position);
            ++players;
        }
        middle = Vector3Scale(middle, 1.0f / (float)players);
        float farthest = HorizontalDistance(player.Position(), middle);
        for (const GuestPeer& peer : guests)
        {
            if (peer.active) farthest = std::max(farthest, HorizontalDistance(peer.figure.position, middle));
        }
        shrinkZone.center = { middle.x, middle.z };
        shrinkZone.startRadius = std::clamp(farthest + 120.0f, 150.0f, 420.0f);
        shrinkZone.elapsed = 0.0f;
        shrinkZone.active = true;
        zoneSendTimer = 0.0f;
        TraceLog(LOG_INFO, "BATTLE: shrinking zone at (%.0f, %.0f), radius %.0f", shrinkZone.center.x, shrinkZone.center.y, shrinkZone.startRadius);
    }
    shrinkZone.elapsed += dt;
    if (coopGuest) return;

    if ((zoneSendTimer -= dt) <= 0.0f)
    {
        zoneSendTimer = 2.0f;
        net.SendBattleZone(shrinkZone.center, shrinkZone.startRadius, shrinkZone.elapsed);
    }
    // Гадна: секундэд амийн 4% (унасан хүн өөрийн хугацаагаар)
    if ((zoneDamageTimer -= dt) > 0.0f) return;
    zoneDamageTimer = 0.5f;
    const float share = 0.02f;
    if (player.IsAlive() && !player.IsDowned() && shrinkZone.Outside(player.Position()))
        player.TakeDamage(share * player.MaxHealth() * kTeamToughness);
    for (int i = 0; i < squad.Total(); ++i)
    {
        const Soldier& soldier = squad.All()[(size_t)i];
        if (soldier.alive && !soldier.downed && soldier.member >= 0 && shrinkZone.Outside(soldier.mover.position))
            squad.DamageFraction(i, share, "хумигдах бүс");
    }
    for (int slot = 0; slot < Net::kMaxGuests; ++slot)
    {
        const RemoteFigure& figure = guests[slot].figure;
        if (guests[slot].active && figure.alive && !(figure.flags & Net::kDowned) && shrinkZone.Outside(figure.position))
            DamageGuest(slot, -share * kTeamToughness);
    }
}

void Game::RecordHostHistory(float dt)
{
    if (coopGuest || !battleActive)
    {
        hostHistory.clear();
        return;
    }
    historyTimer -= dt;
    if (historyTimer > 0.0f) return;
    historyTimer = 0.05f;
    const float now = (float)GetTime();
    HistorySample sample;
    sample.time = now;
    if (player.IsAlive()) sample.bodies.push_back({ Net::kHostPlayer, player.Position() });
    for (int slot = 0; slot < Net::kMaxGuests; ++slot)
    {
        if (guests[slot].active && guests[slot].figure.alive) sample.bodies.push_back({ Net::kGuestPlayerBase + (uint32_t)slot, guests[slot].figure.position });
    }
    for (const Soldier& soldier : squad.All())
    {
        if (soldier.alive && soldier.member >= 0) sample.bodies.push_back({ soldier.id, soldier.mover.position });
    }
    hostHistory.push_back(std::move(sample));
    while (!hostHistory.empty() && now - hostHistory.front().time > 0.8f) hostHistory.erase(hostHistory.begin());
}

void Game::PushFeed(const std::string& text, Color color)
{
    TraceLog(LOG_INFO, "FEED: %s", text.c_str());
    feed.push_back({ text, color, 0.0f });
    while (feed.size() > 5) feed.erase(feed.begin());
}

void Game::UpdateFeed(float dt)
{
    for (FeedLine& line : feed) line.age += dt;
    feed.erase(std::remove_if(feed.begin(), feed.end(), [](const FeedLine& l) { return l.age > 7.0f; }), feed.end());

    // Тулааны эхлэл: хамгаалалтын хугацаа
    battleGrace = std::max(0.0f, battleGrace - dt);
    if (battleActive && !battleWasActive)
    {
        battleGrace = 8.0f;
        PushFeed("ТУЛААН ЭХЭЛЛЭЭ — 8 сек хамгаалалт: байраа эзэл!", { 255, 210, 90, 255 });
    }
    battleWasActive = battleActive;

    const Color ownDown = { 255, 170, 70, 255 }, ownDead = { 255, 90, 80, 255 }, good = { 120, 225, 120, 255 };
    const Color enemyDown = { 150, 210, 255, 255 };
    const std::string& otherName = coopGuest ? hostName : joinRequester;
    const std::string partner = otherName.empty() ? std::string("Найз") : otherName;

    // Өөрөө
    const bool selfDown = player.IsDowned(), selfAlive = player.IsAlive();
    if (feedReady)
    {
        if (selfDown && !feedSelfDown)
        {
            PushFeed("Чи унав — нөхөд босгоно", ownDown);
            ++myStats.downs;
        }
        if (!selfDown && feedSelfDown && selfAlive) PushFeed("Чи босгогдлоо", good);
        if (!selfAlive && feedSelfAlive) PushFeed("Чи амь үрэгдэв", ownDead);
    }
    feedSelfDown = selfDown;
    feedSelfAlive = selfAlive;

    // Нөгөө тоглогч
    const bool present = net.Connected() && (coopGuest || AnyGuest());
    bool feedSeen[Net::kMaxGuests + 1] = {};
    if (present)
    {
        ForEachOtherPlayer([&](const RemoteFigure& other, const std::string& name, int index) {
            feedSeen[index] = true;
            const bool otherAlive = other.alive, otherDown = otherAlive && (other.flags & Net::kDowned);
            if (feedReady)
            {
                const bool hostile = IsEnemy(index);
                const Color down = hostile ? enemyDown : ownDown, dead = hostile ? good : ownDead;
                const std::string shown = name.empty() ? partner : name;
                const std::string who = hostile ? "Дайсан " + shown : shown;
                if (otherDown && !feedOtherDown[index]) PushFeed(who + " унав", down);
                if (!otherDown && feedOtherDown[index] && otherAlive) PushFeed(who + " босгогдлоо", hostile ? ownDown : good);
                if (!otherAlive && feedOtherAlive[index]) PushFeed(who + " амь үрэгдэв", dead);
            }
            feedOtherDown[index] = otherDown;
            feedOtherAlive[index] = otherAlive;
        });
    }
    for (int i = 0; i <= Net::kMaxGuests; ++i)
    {
        if (feedSeen[i]) continue;
        feedOtherDown[i] = false;
        feedOtherAlive[i] = false;
    }
    myStats.kills = missionKills;
    if (present && (statsSendTimer -= dt) <= 0.0f)
    {
        statsSendTimer = 4.0f;
        SendMyStats();
    }

    // Багийн дайчид (хоёр тал): id-аар нь өмнөх төлөвтэй харьцуулна
    struct Now
    {
        uint16_t id;
        int member;
        bool mine, alive, downed;
        int owner; // хост: зочны дугаар (-1 = хост)
        bool enemy;
    };
    std::vector<Now> now;
    if (coopGuest)
    {
        for (const Net::SoldierState& s : guestView.soldiers)
        {
            const bool enemy = battleActive && !s.guest && s.team != OwnTeam();
            if (!s.foreign || enemy) now.push_back({ s.id, s.member, s.guest != 0, s.alive != 0, s.alive == 2, -1, enemy }); // (бусад зочдын багийг бичихгүй)
        }
    }
    else
    {
        for (const Soldier& s : squad.All()) now.push_back({ s.id, s.member, !s.guestTeam, s.alive, s.downed, s.guestOwner, battleActive && SoldierTeam(s) != OwnTeam() });
    }
    std::vector<FeedMemo> next;
    next.reserve(now.size());
    for (const Now& s : now)
    {
        const auto memo = std::find_if(feedMemo.begin(), feedMemo.end(), [&](const FeedMemo& m) { return m.id == s.id; });
        // (тулаангүй үед элсүүлсэн жирийн цэргүүдийг бичихгүй — хэт олон)
        if (feedReady && memo != feedMemo.end() && (s.member >= 0 || battleActive))
        {
            const bool enemy = s.enemy;
            std::string name = s.member >= 0 ? TeamMemberName(s.member) : "Цэрэг";
            if (enemy) name = "Дайсны " + name;
            else if (!s.mine) name = (s.owner >= 0 ? guests[s.owner].name : partner) + ": " + name;
            if (s.alive && s.downed && !memo->downed) PushFeed(name + " унав", enemy ? enemyDown : ownDown);
            else if (s.alive && !s.downed && memo->downed) PushFeed(name + " босгогдлоо", enemy ? ownDown : good);
            else if (!s.alive && memo->alive) PushFeed(name + " амь үрэгдэв", enemy ? good : ownDead);
        }
        next.push_back({ s.id, s.alive, s.downed });
    }
    feedMemo.swap(next);
    feedReady = state == GameState::Playing;
}

void Game::DrawFeed() const
{
    float y = (float)ViewHeight() * 0.36f;
    const float right = (float)ViewWidth() - 96.0f; // (ирмэгийн даалгаврын тэмдгүүдээс дотогш)
    if (battleActive && battleGrace > 0.0f)
    {
        const char* text = TextFormat("ХАМГААЛАЛТ  %d", (int)std::ceil(battleGrace));
        const int w = Ui::MeasureBold(text, 20);
        const Rectangle pill = { (float)ViewWidth() * 0.5f - (float)w * 0.5f - 14.0f, 184.0f, (float)w + 28.0f, 32.0f };
        Ui::Fill(pill, Fade({ 20, 30, 43, 255 }, 0.85f));
        Ui::TextBold(text, (int)pill.x + 14, (int)pill.y + 6, 20, { 255, 210, 90, 255 });
    }
    else if (shrinkZone.active && state == GameState::Playing)
    {
        // Хумигдах бүс: үлдсэн хугацаа / радиус; гадна бол улаан анхааруулга
        const bool outside = shrinkZone.Outside(player.Position()) && player.IsAlive();
        const float wait = ShrinkZone::kDelay - shrinkZone.elapsed;
        const int distance = (int)HorizontalDistance(player.Position(), { shrinkZone.center.x, 0.0f, shrinkZone.center.y });
        const char* text = outside ? TextFormat("БҮСЭЭС ГАДУУР — буцаж ор! (%d м)", distance - (int)shrinkZone.Radius())
                           : wait > 0.0f ? TextFormat("Бүс %d сек дараа хумигдана  ·  %d м", (int)std::ceil(wait), (int)shrinkZone.Radius())
                                         : TextFormat("Бүс хумигдаж байна  ·  %d м", (int)shrinkZone.Radius());
        const Color color = outside ? Color{ 255, 90, 80, 255 } : Color{ 255, 210, 90, 255 };
        const int w = Ui::MeasureBold(text, 18);
        const Rectangle pill = { (float)ViewWidth() * 0.5f - (float)w * 0.5f - 14.0f, 184.0f, (float)w + 28.0f, 30.0f };
        Ui::Fill(pill, Fade({ 20, 30, 43, 255 }, 0.85f));
        Ui::TextBold(text, (int)pill.x + 14, (int)pill.y + 5, 18, color);
        if (outside)
        {
            const float pulse = 0.18f + 0.1f * std::sin((float)GetTime() * 5.0f);
            const int vw = ViewWidth(), vh = ViewHeight();
            DrawRectangleGradientV(0, 0, vw, vh / 5, Fade(RED, pulse), BLANK);
            DrawRectangleGradientV(0, vh - vh / 5, vw, vh / 5, BLANK, Fade(RED, pulse));
        }
    }
    if (state == GameState::Playing && !InTouchMode() && !camera.IsScoped())
    {
        // Тусгай чадварын бэлэн эсэх: зэвсгийн самбарын дээр
        const int kind = std::clamp(activeMember, 0, 2);
        const bool ready = abilityCooldown[kind] <= 0.0f;
        const char* text = ready ? TextFormat("U \xE2\x80\x94 %s", AbilityName(kind))
                                 : TextFormat("%s  %d", AbilityName(kind), (int)std::ceil(abilityCooldown[kind]));
        const int w = Ui::MeasureBold(text, 15);
        const Rectangle r = { (float)ViewWidth() - (float)w - 36.0f, (float)ViewHeight() - 326.0f, (float)w + 20.0f, 24.0f };
        Ui::Fill(r, Fade({ 20, 30, 43, 255 }, 0.75f));
        if (!ready)
        {
            const float part = 1.0f - abilityCooldown[kind] / kAbilityCooldown[kind];
            DrawRectangleRec({ r.x + 6.0f, r.y + r.height - 4.0f, (r.width - 12.0f) * part, 2.0f }, { 150, 210, 255, 200 });
        }
        Ui::TextBold(text, (int)r.x + 10, (int)r.y + 4, 15, ready ? Color{ 150, 230, 150, 255 } : Ui::kTextDim);
    }
    for (const FeedLine& line : feed)
    {
        const float alpha = std::clamp(7.0f - line.age, 0.0f, 1.0f);
        const int w = Ui::MeasureBold(line.text.c_str(), 15);
        const Rectangle r = { right - (float)w - 20.0f, y, (float)w + 20.0f, 24.0f };
        Ui::Fill(r, Fade({ 20, 30, 43, 255 }, 0.78f * alpha));
        DrawRectangleRec({ r.x + r.width - 4.0f, r.y + 4.0f, 3.0f, r.height - 8.0f }, Fade(line.color, alpha));
        Ui::TextBold(line.text.c_str(), (int)r.x + 8, (int)r.y + 4, 15, Fade(line.color, alpha));
        y += 28.0f;
    }
}

// ---------------------------------------------------------------- Дүрийн тусгай чадвар

const char* Game::AbilityName(int kind)
{
    switch (kind)
    {
    case 0: return "Сум түгээх";
    case 1: return "Унаа засах";
    default: return "Тагнуул";
    }
}

void Game::HandleAbilityInput(float dt)
{
    for (float& wait : abilityCooldown) wait = std::max(0.0f, wait - dt);
    scanTimer = std::max(0.0f, scanTimer - dt);
    const bool test = options.screenshotPath && std::getenv("ZM_ABILITY") && missionFrame == 60; // туршилт
    if ((!InKeyPressed(KEY_U) && !test) || !player.IsAlive() || player.IsDowned()) return;
    const int kind = std::clamp(activeMember, 0, 2);
    if (abilityCooldown[kind] > 0.0f)
    {
        SetNotice(TextFormat("%s: %d сек хүлээнэ", AbilityName(kind), (int)std::ceil(abilityCooldown[kind])), 1.5f);
        return;
    }
    int vehicle = -1;
    if (kind == 1)
    {
        vehicle = garage.IsDriving() ? garage.Driven() : garage.Nearest(player.Position(), 7.0f);
        if (vehicle < 0 || garage.At(vehicle).wrecked)
        {
            SetNotice("Унаа засах: эвдэрсэн унааны дэргэд (7 м) очно уу", 2.0f);
            return;
        }
        const Vehicle& car = garage.At(vehicle);
        if (car.health >= SpecFor(car.type).maxHealth - 0.5f && car.flatTires == 0)
        {
            SetNotice("Энэ унаа бүрэн бүтэн байна", 1.5f);
            return;
        }
    }
    abilityCooldown[kind] = kAbilityCooldown[kind];
    ApplyAbility(kind, player.Position(), vehicle, true);
    if (net.Connected() && (coopGuest || AnyGuest()) && !battleActive) net.SendAbility(kind, player.Position(), vehicle);
}

void Game::ApplyAbility(int kind, Vector3 position, int vehicle, bool mine)
{
    const std::string who = mine ? std::string("Чи") : (actorName.empty() ? std::string("Найз") : actorName);
    switch (kind)
    {
    case 0:
        // Сум түгээх: өөртөө ба ойрын нөхөрт нөөц сум, гранат
        if (mine || HorizontalDistance(player.Position(), position) < kAbilityRange)
        {
            ammoReserve += 150;
            arsenal.AddGrenades(1);
            Audio::Play(Sfx::Reload, player.Position(), 0.8f);
            SetNotice(mine ? "СУМ ТҮГЭЭЛЭЭ: +150 сум, +1 гранат (ойрын нөхөрт ч)" : who + " сум өглөө: +150 сум, +1 гранат", 2.5f);
        }
        PushFeed(who + ": сум түгээв", { 120, 225, 120, 255 });
        break;
    case 1:
        if (vehicle >= 0 && vehicle < garage.Count())
        {
            garage.Repair(vehicle, SpecFor(garage.At(vehicle).type).maxHealth * 0.5f);
            Audio::Play(Sfx::Reload, garage.At(vehicle).position, 0.8f, 0.7f);
            if (mine) SetNotice("УНАА ЗАСЛАА: +50% бат бөх, дугуй сольсон", 2.5f);
        }
        PushFeed(who + ": унаа засав", { 120, 225, 120, 255 });
        break;
    default:
        // Тагнуул: ойрын зомбинууд 10 секунд хананы цаанаас ч харагдана (хоёр тоглогчид)
        scanTimer = kScanTime;
        scanCenter = position;
        Audio::Play(Sfx::Marker, player.Position(), 0.8f, 0.7f);
        if (mine) SetNotice("ТАГНУУЛ: ойрын зомбинууд 10 сек тэмдэглэгдлээ", 2.5f);
        PushFeed(who + ": тагнуул — зомбинууд тэмдэглэгдэв", { 150, 210, 255, 255 });
        break;
    }
}

// ---------------------------------------------------------------- Тэмдэг (ping)

namespace
{
    enum PingKind { kPingHere = 0, kPingZombie, kPingVehicle, kPingMe, kPingKindCount };
    constexpr float kPingLife = 10.0f;
    constexpr size_t kPingMax = 4; // нэг тал бүрийн зэрэг харагдах тэмдэг
}

const char* Game::PingText(int kind, bool mine)
{
    switch (kind)
    {
    case kPingZombie: return mine ? "Зомби (би)" : "Зомби!";
    case kPingVehicle: return mine ? "Унаа (би)" : "Унаа энд";
    case kPingMe: return mine ? "Би энд" : "Найз энд байна";
    default: return mine ? "Энд (би)" : "Энд ир!";
    }
}

void Game::AddPing(Vector3 position, int kind, bool mine)
{
    if (kind < 0 || kind >= kPingKindCount) kind = kPingHere;
    // Нэг талын хуучин тэмдгүүд: хэт олон бол хамгийн хуучныг арилгана
    size_t own = 0;
    for (const PingMark& ping : pings) own += ping.mine == mine ? 1 : 0;
    if (own >= kPingMax)
    {
        for (size_t i = 0; i < pings.size(); ++i)
        {
            if (pings[i].mine != mine) continue;
            pings.erase(pings.begin() + (long)i);
            break;
        }
    }
    pings.push_back({ position, kind, 0.0f, mine });
    Audio::Play(Sfx::Marker, player.Position(), mine ? 0.45f : 0.8f, kind == kPingZombie ? 0.9f : 1.6f);
    if (!mine)
    {
        const std::string& who = actorName;
        const int meters = (int)HorizontalDistance(player.Position(), position);
        AddChatLine(TextFormat("%s: %s (%d м)", who.empty() ? "Найз" : who.c_str(), PingText(kind, false), meters), false);
    }
}

void Game::PlacePing(Vector3 position, int kind)
{
    AddPing(position, kind, true);
    if (net.Connected() && !battleActive) net.SendPing(kind, position);
}

void Game::HandlePingInput(float dt)
{
    pingCooldown = std::max(0.0f, pingCooldown - dt);
    for (PingMark& ping : pings) ping.age += dt;
    pings.erase(std::remove_if(pings.begin(), pings.end(), [](const PingMark& p) { return p.age > kPingLife; }), pings.end());
    if (pingCooldown > 0.0f || camera.IsScoped()) return;
    bool test = false;
    if (options.ping && (pingTestTimer += dt) > 2.0f)
    {
        test = true;
        options.ping = false;
    }
    if (!test && !InKeyPressed(KEY_X) && !InMousePressed(MOUSE_BUTTON_MIDDLE)) return;

    // Харж буй цэг (дэлгэцийн төв): эхлээд зомби, дараа нь унаа, эс бөгөөс газар / хана
    const Camera3D& view = camera.Get();
    const Ray ray = { view.position, Vector3Normalize(Vector3Subtract(view.target, view.position)) };
    const float reach = 320.0f;
    float distance = world.RayDistance(ray, reach);
    int kind = kPingHere;
    Vector3 at = Vector3Add(ray.position, Vector3Scale(ray.direction, std::max(0.0f, distance - 0.3f)));
    const ZombieHit hit = horde.Raycast(ray, 0.5f, distance);
    float vehicleDistance = 0.0f;
    const int vehicle = garage.Raycast(ray, 0.5f, distance, -1, -1, vehicleDistance);
    if (hit.index >= 0 && (vehicle < 0 || hit.distance < vehicleDistance))
    {
        kind = kPingZombie;
        at = horde.At(hit.index).mover.position;
    }
    else if (vehicle >= 0)
    {
        kind = kPingVehicle;
        at = Vector3Add(ray.position, Vector3Scale(ray.direction, vehicleDistance));
    }
    else if (distance >= reach - 0.01f)
    {
        return; // тэнгэр рүү: юу ч заахгүй
    }
    PlacePing(at, kind);
    pingCooldown = 0.5f;
}

// ---------------------------------------------------------------- Чат (хамтарсан тоглолт)

namespace
{
    // Сүүлчийнх нь бичвэр биш: өөрийн байршлыг тэмдэглэнэ (утсан дээр X товчгүй тул)
    const char* const kChatPhrases[] = { "Над руу ир!", "Тусламж хэрэгтэй!", "Сум дууслаа!", "Зомби олон байна!", "Намайг хамгаал!",
                                         "Хүлээж бай", "Явцгаая!", "Баярлалаа", "Миний байршил" };
    constexpr int kChatPhraseCount = 9;
    constexpr int kChatPhraseLocation = 8;
    const int kChatField = 40;          // утасны гарын <input> (WebFieldPlace): нэвтрэх цонхны талбаруудаас тусдаа
    const float kChatLineTime = 14.0f;  // мессеж ийм удаан харагдана
    const size_t kChatMaxBytes = 200;   // (Net: SendChat)
    const size_t kChatLines = 6;
    const int kChatTextSize = 15;
    const float kChatWidth = 440.0f;    // мессежийн мөрийн өргөн (үүнээс урт бол дараагийн мөрөнд)

    // UTF-8 мөрийн сүүлийн тэмдэгтийг устгана
    void PopCodepoint(std::string& text)
    {
        while (!text.empty() && ((unsigned char)text.back() & 0xC0) == 0x80) text.pop_back();
        if (!text.empty()) text.pop_back();
    }

    // Үгээр нь мөр болгон хуваана (нэг үг хэт урт бол тэр чигээр нь)
    std::vector<std::string> WrapChat(const std::string& text)
    {
        std::vector<std::string> lines;
        std::string line, word;
        auto flush = [&]() {
            const std::string joined = line.empty() ? word : line + " " + word;
            if (!line.empty() && (float)Ui::Measure(joined.c_str(), kChatTextSize) > kChatWidth)
            {
                lines.push_back(line);
                line = word;
            }
            else
            {
                line = joined;
            }
            word.clear();
        };
        for (char c : text)
        {
            if (c == ' ') flush();
            else word.push_back(c);
        }
        flush();
        if (!line.empty()) lines.push_back(line);
        return lines;
    }
}

bool Game::ChatAvailable() const
{
    return state == GameState::Playing && (coopGuest || AnyGuest()) && net.Connected();
}

Rectangle Game::ChatButtonRect() const
{
    // Дээд мөрөнд, өдрийн цагийн дүрсний зүүн талд
    return { (float)ViewWidth() * 0.5f - 150.0f, 14.0f, 86.0f, 38.0f };
}

Rectangle Game::ChatBarRect() const
{
    // Дэлгэцийн дээд хэсэгт: утасны гар доод талыг дардаг
    const float width = std::min(570.0f, (float)ViewWidth() - 40.0f);
    return { ((float)ViewWidth() - width) * 0.5f, 64.0f, width, 44.0f };
}

Rectangle Game::ChatPhraseRect(int index) const
{
    const Rectangle bar = ChatBarRect();
    const float cell = bar.width / 3.0f;
    return { bar.x + (float)(index % 3) * cell + 3.0f, bar.y + bar.height + 10.0f + (float)(index / 3) * 46.0f, cell - 6.0f, 40.0f };
}

void Game::AddChatLine(const std::string& text, bool mine, const std::string& sender)
{
    TraceLog(LOG_INFO, "CHAT: %s", text.c_str());
    chatLog.push_back({ text, 0.0f, mine, sender });
    while (chatLog.size() > kChatLines) chatLog.erase(chatLog.begin());
}

void Game::SendChatLine(const std::string& raw)
{
    const std::string text = FilterChat(raw); // (хүлээн авагч ч шүүнэ: хуучин хувилбарын тоглоомд ч цэвэр очно)
    net.SendChat(text);
    AddChatLine("Би: " + text, true);
}

std::vector<Game::ChatPeer> Game::ChatPeers() const
{
    std::vector<ChatPeer> peers;
    if (coopGuest)
    {
        if (!hostName.empty()) peers.push_back({ 0, hostName, -1 });
        const std::string self = Account::SignedIn() ? Account::Name() : std::string();
        for (int i = 0; i < Net::kMaxGuests; ++i)
        {
            const std::string& name = rosterNames[i];
            if (!name.empty() && name != self) peers.push_back({ i + 1, name, -1 });
        }
    }
    else
    {
        for (int i = 0; i < Net::kMaxGuests; ++i)
        {
            if (guests[i].active && !guests[i].name.empty()) peers.push_back({ i + 1, guests[i].name, guests[i].player });
        }
    }
    if (peers.size() > 5) peers.resize(5);
    return peers;
}

bool Game::ChatMuted(const std::string& name) const
{
    return !name.empty() && std::find(progress.muted.begin(), progress.muted.end(), name) != progress.muted.end();
}

void Game::ToggleChatMute(const std::string& name)
{
    if (name.empty()) return;
    auto found = std::find(progress.muted.begin(), progress.muted.end(), name);
    if (found != progress.muted.end())
    {
        progress.muted.erase(found);
        SetNotice(TextFormat("%s-ийн мессеж дахин харагдана", name.c_str()), 3.0f);
    }
    else
    {
        progress.muted.push_back(name);
        // Өмнөх мессежүүд нь ч алга болно
        chatLog.erase(std::remove_if(chatLog.begin(), chatLog.end(), [&](const ChatLine& line) { return line.sender == name; }),
                      chatLog.end());
        SetNotice(TextFormat("%s блоклогдлоо: мессеж нь харагдахгүй", name.c_str()), 3.0f);
    }
    SaveProgress(progress);
}

void Game::ReportChatPeer(const ChatPeer& peer)
{
    if (std::find(chatReported.begin(), chatReported.end(), peer.name) != chatReported.end())
    {
        SetNotice("Энэ тоглогчийн талаар гомдол илгээсэн", 3.0f);
        return;
    }
    std::vector<std::string> messages;
    for (const ChatLine& line : chatLog)
    {
        if (line.sender == peer.name) messages.push_back(line.text);
    }
    chatReported.push_back(peer.name);
    Account::ReportChat(peer.name, peer.account, messages);
}

Rectangle Game::ChatPeerRect(int index) const
{
    const Rectangle bar = ChatBarRect();
    const Rectangle last = ChatPhraseRect(kChatPhraseCount - 1);
    return { bar.x, last.y + last.height + 14.0f + (float)index * 46.0f, bar.width, 40.0f };
}

Rectangle Game::ChatPeerButton(int index, bool report) const
{
    const Rectangle row = ChatPeerRect(index);
    const float width = 128.0f;
    return { row.x + row.width - (report ? width : width * 2.0f + 8.0f) - 4.0f, row.y + 4.0f, width, row.height - 8.0f };
}

void Game::CloseChat()
{
    chatOpen = false;
    chatDraft.clear();
    WebFieldBlur();
    while (GetCharPressed() != 0) {}
    if (!InTouchMode() && state == GameState::Playing && !paused && !journalOpen && !shopOpen && !fullMap.IsOpen()) LockCursor();
}

bool Game::UpdateChat(float dt)
{
    for (ChatLine& line : chatLog) line.age += dt;
    if (!ChatAvailable())
    {
        if (chatOpen) CloseChat();
        return false;
    }
    if (options.chat && (chatTestTimer += dt) > 3.0f)
    {
        SendChatLine(options.chat); // туршилт (--chat)
        options.chat = nullptr;
    }
    const bool touch = InTouchMode();
    const bool tapped = InMousePressed(MOUSE_BUTTON_LEFT);
    const Vector2 pointer = InPointer();
    if (!chatOpen)
    {
        // Компьютер: Enter. Утас: "ЧАТ" товч.
        const bool open = touch ? tapped && CheckCollisionPointRec(pointer, ChatButtonRect()) : InKeyPressed(KEY_ENTER);
        if (!open || paused) return false;
        chatOpen = true;
        chatDraft.clear();
        while (GetCharPressed() != 0) {}
        if (!touch) EnableCursor(); // бэлэн хэллэгийг хулганаар сонгоно
        return true;
    }

    // Утасны гар (хөтөч): хуудасны <input>-д бичсэнийг авна, гарын "Done" — илгээх
    char buffer[512];
    bool send = false;
    if (WebFieldPoll(buffer, (int)sizeof(buffer), send) == kChatField) chatDraft = buffer;
    if (!touch)
    {
        for (int code = GetCharPressed(); code != 0; code = GetCharPressed())
        {
            int size = 0;
            const char* utf8 = CodepointToUTF8(code, &size);
            if (code >= 32 && chatDraft.size() + (size_t)size <= kChatMaxBytes) chatDraft.append(utf8, (size_t)size);
        }
        if (IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) PopCodepoint(chatDraft);
        if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER)) send = true;
    }
    if (chatDraft.size() > kChatMaxBytes) chatDraft.resize(kChatMaxBytes);
    const std::vector<ChatPeer> peers = ChatPeers();
    if (tapped)
    {
        // Android: бичих мөрийг товшвол утасны гар (үг таамаглахгүй) нээгдэнэ (хөтөч дээр хуруу <input>-д шууд хүрнэ)
        if (touch && CheckCollisionPointRec(pointer, ChatBarRect())) NativeFieldOpen(kChatField, 4, -1, chatDraft.c_str());
        for (int i = 0; i < kChatPhraseCount; ++i)
        {
            if (!CheckCollisionPointRec(pointer, ChatPhraseRect(i))) continue;
            if (i == kChatPhraseLocation) PlacePing(player.Position(), kPingMe);
            else SendChatLine(kChatPhrases[i]);
            CloseChat();
            return true;
        }
        // Тоглогч бүрийн мөр: блоклох / гомдол мэдүүлэх (App Store 1.2)
        for (int i = 0; i < (int)peers.size(); ++i)
        {
            if (CheckCollisionPointRec(pointer, ChatPeerButton(i, false)))
            {
                ToggleChatMute(peers[(size_t)i].name);
                return true;
            }
            if (CheckCollisionPointRec(pointer, ChatPeerButton(i, true)))
            {
                ReportChatPeer(peers[(size_t)i]);
                return true;
            }
            if (CheckCollisionPointRec(pointer, ChatPeerRect(i))) return true; // (мөрийн хоосон хэсэг: цонх хаагдахгүй)
        }
        // Утас: товчийг дахин, эсвэл цонхны гадна товшвол хаана
        const Rectangle bar = ChatBarRect();
        const Rectangle last = peers.empty() ? ChatPhraseRect(kChatPhraseCount - 1) : ChatPeerRect((int)peers.size() - 1);
        const Rectangle panel = { bar.x - 10.0f, bar.y - 10.0f, bar.width + 20.0f, last.y + last.height + 20.0f - bar.y };
        if (touch && (CheckCollisionPointRec(pointer, ChatButtonRect()) || !CheckCollisionPointRec(pointer, panel)))
        {
            CloseChat();
            return false;
        }
    }
    if (send)
    {
        const size_t first = chatDraft.find_first_not_of(' '), last = chatDraft.find_last_not_of(' ');
        if (first != std::string::npos) SendChatLine(chatDraft.substr(first, last - first + 1));
        CloseChat();
    }
    return true;
}

void Game::DrawChat() const
{
    const bool touch = InTouchMode();
    // Мессежүүд: зүүн талд, хуучирсан нь бүдгэрч алга болно (чат нээлттэй үед бүгд)
    float y = 168.0f;
    for (const ChatLine& line : chatLog)
    {
        const float alpha = chatOpen ? 1.0f : std::clamp((kChatLineTime - line.age) / 2.0f, 0.0f, 1.0f);
        if (alpha <= 0.0f) continue;
        for (const std::string& part : WrapChat(line.text))
        {
            const int width = Ui::Measure(part.c_str(), kChatTextSize);
            Ui::Fill({ 12.0f, y - 2.0f, (float)width + 16.0f, 24.0f }, Fade(Ui::kPanel, alpha));
            Ui::Text(part.c_str(), 20, (int)y + 1, kChatTextSize, Fade(line.mine ? Ui::kAccent : Ui::kText, alpha));
            y += 27.0f;
        }
    }
    if (!ChatAvailable()) return;
    if (!touch && !chatOpen) Ui::Text(battleActive ? "Enter — чат" : "Enter — чат  ·  X — тэмдэг", 18, (int)y + 2, 13, Fade(Ui::kTextDim, 0.7f));
    if (touch)
    {
        const Rectangle button = ChatButtonRect();
        Ui::Panel(button, chatOpen ? Ui::kAccentDark : Ui::kPanel, 10.0f);
        Ui::Outline(button, chatOpen ? Ui::kAccent : Ui::kBorder, 1.5f, 10.0f);
        Ui::TextBold("ЧАТ", (int)(button.x + (button.width - (float)Ui::MeasureBold("ЧАТ", 17)) * 0.5f), (int)button.y + 9, 17, Ui::kText);
    }
    if (!chatOpen)
    {
        WebFieldsEnd(); // (утасны гарын талбарыг нууна)
        return;
    }
    const Rectangle bar = ChatBarRect();
    Ui::PanelAccent(bar, Ui::kInfo, { 20, 30, 43, 235 });
    const bool empty = chatDraft.empty();
    std::string shown = empty ? std::string(touch ? (WebIsTouchDevice() ? "Энд товшиж бичнэ үү, эсвэл доороос сонго" : "Доороос сонгоно уу")
                                                  : "Бичээд Enter дарна уу (Esc — хаах)")
                              : chatDraft;
    if (!touch && !empty && std::fmod(GetTime(), 1.0) < 0.5) shown += "|";
    Ui::Text(shown.c_str(), (int)bar.x + 14, (int)(bar.y + (bar.height - 20.0f) * 0.5f), 17, empty ? Ui::kTextDim : Ui::kText);
    for (int i = 0; i < kChatPhraseCount; ++i)
    {
        const Rectangle r = ChatPhraseRect(i);
        Ui::Panel(r, { 20, 30, 43, 220 }, 8.0f);
        Ui::Outline(r, Ui::kBorder, 1.0f, 8.0f);
        Ui::Text(kChatPhrases[i], (int)(r.x + (r.width - (float)Ui::Measure(kChatPhrases[i], 14)) * 0.5f), (int)r.y + 12, 14, Ui::kText);
    }
    // Бусад тоглогч: нэр, блоклох, гомдол мэдүүлэх
    const std::vector<ChatPeer> peers = ChatPeers();
    for (int i = 0; i < (int)peers.size(); ++i)
    {
        const ChatPeer& peer = peers[(size_t)i];
        const Rectangle row = ChatPeerRect(i);
        const bool muted = ChatMuted(peer.name);
        Ui::Panel(row, { 14, 20, 30, 225 }, 8.0f);
        Ui::Outline(row, Ui::kBorder, 1.0f, 8.0f);
        Ui::Text(peer.name.c_str(), (int)row.x + 14, (int)row.y + 10, 16, muted ? Ui::kTextDim : Ui::kText);
        const Rectangle mute = ChatPeerButton(i, false), report = ChatPeerButton(i, true);
        const char* muteLabel = muted ? "БЛОКООС ГАРГАХ" : "БЛОКЛОХ";
        Ui::Panel(mute, muted ? Ui::kPanel : Color{ 60, 44, 20, 235 }, 6.0f);
        Ui::Outline(mute, Ui::kBorder, 1.0f, 6.0f);
        Ui::TextBold(muteLabel, (int)(mute.x + (mute.width - (float)Ui::MeasureBold(muteLabel, 13)) * 0.5f), (int)mute.y + 8, 13, Ui::kText);
        Ui::Panel(report, { 80, 26, 26, 235 }, 6.0f);
        Ui::Outline(report, { 240, 110, 100, 160 }, 1.0f, 6.0f);
        Ui::TextBold("ГОМДОЛ", (int)(report.x + (report.width - (float)Ui::MeasureBold("ГОМДОЛ", 13)) * 0.5f), (int)report.y + 8, 13,
                     { 255, 190, 180, 255 });
    }
    // Утасны гар (хөтөч): бичих мөрийн дээр үл үзэгдэх <input>
    if (touch)
    {
        const float w = (float)ViewWidth(), h = (float)ViewHeight();
        WebFieldPlace(kChatField, bar.x / w, bar.y / h, bar.width / w, bar.height / h, 4, -1, chatDraft.c_str());
    }
    WebFieldsEnd();
}


// ---------------------------------------------------------------- Хамтын тоглолт, тулаан дууссаны мэдээ

void Game::OpenEndDialog(const std::string& title, const std::string& detail, bool battle)
{
    endDialog.open = true;
    endDialog.battle = battle;
    endDialog.title = title;
    endDialog.detail = detail;
    TraceLog(LOG_INFO, "COOP: end dialog \"%s\"", title.c_str());
}

bool Game::EndDialogHasBattle() const
{
    return Account::ServerShop(); // (нээлттэй өрөөний тулаан: данстай үед л)
}

bool Game::EndDialogHasCode() const
{
    return Account::ServerShop() || net.UsesRoomCodes();
}

Rectangle Game::EndDialogPanel() const
{
    const float width = 520.0f, height = 250.0f;
    return { ((float)ViewWidth() - width) * 0.5f, ((float)ViewHeight() - height) * 0.5f, width, height };
}

Rectangle Game::EndDialogButton(int index) const
{
    // Байгаа товчнуудыг доод мөрөнд тэгш хуваана
    const Rectangle panel = EndDialogPanel();
    int count = 0, order = -1;
    for (int i = 0; i < 3; ++i)
    {
        const bool shown = i == 0 || (i == 1 && EndDialogHasBattle()) || (i == 2 && EndDialogHasCode());
        if (!shown) continue;
        if (i == index) order = count;
        ++count;
    }
    if (order < 0) return { 0.0f, 0.0f, 0.0f, 0.0f };
    const float gap = 12.0f, margin = 24.0f;
    const float width = (panel.width - 2.0f * margin - gap * (float)(count - 1)) / (float)count;
    return { panel.x + margin + (float)order * (width + gap), panel.y + panel.height - 74.0f, width, 50.0f };
}

void Game::UpdateEndDialog()
{
    if (!InMousePressed(MOUSE_BUTTON_LEFT) && !InKeyPressed(KEY_ENTER)) return;
    const Vector2 pointer = InPointer();
    auto hit = [&](int i) { const Rectangle r = EndDialogButton(i); return r.width > 0.0f && CheckCollisionPointRec(pointer, r); };
    if (InKeyPressed(KEY_ENTER) || hit(0))
    {
        endDialog.open = false; // газрын зураг
        return;
    }
    if (hit(1))
    {
        endDialog.open = false;
        if (Account::GoldAvailable() >= Account::RoomEntry())
        {
            OpenRoomBrowser(); // UpdateCoopMap-ийн "ТУЛААН ХАЙХ"-тай ижил: өрөөнүүдээс сонгоно
        }
        else
        {
            coopStatus = TextFormat("Тулаанд %d Gold хэрэгтэй (танд %d). Найзтайгаа кодоор үнэгүй тоглоорой",
                                    Account::RoomEntry(), Account::GoldAvailable());
        }
        return;
    }
    if (hit(2))
    {
        endDialog.open = false;
        OpenCodeEntry();
    }
}

void Game::DrawEndDialog() const
{
    Ui::Backdrop(0.72f);
    const Rectangle panel = EndDialogPanel();
    const Color accent = endDialog.battle ? Ui::kDanger : Ui::kAccent;
    Ui::Panel(panel, { 20, 30, 43, 248 });
    Ui::CornerBrackets(panel, accent, 14.0f, 2.0f);
    const char* title = endDialog.title.c_str();
    Ui::TextDisplay(title, (int)(panel.x + (panel.width - (float)Ui::MeasureDisplay(title, 28, 0.06f)) * 0.5f), (int)panel.y + 28, 28, accent, 0.06f);
    const char* detail = endDialog.detail.c_str();
    Ui::Text(detail, (int)(panel.x + (panel.width - (float)Ui::Measure(detail, 16)) * 0.5f), (int)panel.y + 78, 16, Ui::kText);
    const char* hint = "Дараа нь юу хийх вэ?";
    Ui::Text(hint, (int)(panel.x + (panel.width - (float)Ui::Measure(hint, 14)) * 0.5f), (int)panel.y + 112, 14, Ui::kTextDim);
    static const char* const labels[3] = { "ГАЗРЫН ЗУРАГ", "ДАХИН ТУЛААН", "КОДООР ХАМТ" };
    for (int i = 0; i < 3; ++i)
    {
        const Rectangle r = EndDialogButton(i);
        if (r.width <= 0.0f) continue;
        const bool primary = i == (endDialog.battle && EndDialogHasBattle() ? 1 : 0);
        const bool hover = !InTouchMode() && CheckCollisionPointRec(InPointer(), r);
        Ui::Button(r, labels[i], primary ? (endDialog.battle ? Ui::ButtonKind::Danger : Ui::ButtonKind::Primary) : Ui::ButtonKind::Secondary,
                   hover, 17);
    }
}


// ---------------------------------------------------------------- Шинэ хувилбар (Windows, Android)

namespace
{
    // Тоглоомын вэб сайт: татах файлууд download/ хавтаст (tools/build_installer.ps1, tools/build_android.ps1 бэлтгэнэ)
    const char* const kDefaultSiteUrl = "https://play-zombie.apps.mn/";
    // (туршилт: ZM_SITE_URL орчны хувьсагчаар өөр сайт)
    std::string SiteUrl()
    {
        const char* custom = std::getenv("ZM_SITE_URL");
        return custom && *custom ? std::string(custom) : std::string(kDefaultSiteUrl);
    }
#if defined(__ANDROID__)
    const char* const kUpdatePlatform = "android";
    const char* const kUpdateFile = "ZombieMongolia.apk";
#else
    const char* const kUpdatePlatform = "windows";
    const char* const kUpdateFile = "ZombieMongolia_Setup.exe";
#endif
}

bool Game::UpdateVersionCheck()
{
#if defined(__EMSCRIPTEN__) || defined(ZM_IOS)
    return false; // (хөтөч: web/shell.html; iOS: зөвхөн App Store-оор шинэчлэгдэнэ)
#elif defined(ZM_PLAY_STORE)
    return false; // Google Play: апп зөвхөн Play-ээр шинэчлэгдэнэ (Play-ийн дүрэм)
#else
    if (options.screenshotPath && !options.apiBase && !std::getenv("ZM_SITE_URL")) return false; // туршилт: сүлжээнд гарахгүй
    if (!updateChecked)
    {
        updateChecked = true;
        updateRequest = Online::Send("GET", SiteUrl() + "download/" + kUpdatePlatform + "-version.txt", "", "");
    }
    if (updateRequest >= 0)
    {
        int status = 0;
        std::string body;
        if (Online::Poll(updateRequest, status, body))
        {
            updateRequest = -1;
            // Build-ийн цаг "YYYY-MM-DD HH:MM": мөрөөр харьцуулахад хугацааны дараалал
            const size_t first = body.find_first_not_of(" \r\n\t"), last = body.find_last_not_of(" \r\n\t");
            const std::string latest = first == std::string::npos ? std::string() : body.substr(first, last - first + 1);
            updateAvailable = status == 200 && latest.size() == 16 && latest > std::string(BuildStamp());
            TraceLog(LOG_INFO, "UPDATE: latest %s build \"%s\", this build %s%s", kUpdatePlatform, latest.c_str(), BuildStamp(),
                     updateAvailable ? " (update available)" : "");
        }
    }
    if (!updateAvailable || updateClosed || !InMousePressed(MOUSE_BUTTON_LEFT)) return false;
    const Vector2 pointer = InPointer();
    if (CheckCollisionPointRec(pointer, UpdateCloseRect()))
    {
        updateClosed = true;
        return true;
    }
    if (CheckCollisionPointRec(pointer, UpdateButtonRect()))
    {
        Online::OpenUrl(SiteUrl() + "download/" + kUpdateFile); // хөтөч татаж авна (суулгагч / APK)
        return true;
    }
    return CheckCollisionPointRec(pointer, UpdateBannerRect());
#endif
}

Rectangle Game::UpdateBannerRect() const
{
    const float width = 470.0f;
    return { ((float)ViewWidth() - width) * 0.5f, 10.0f, width, 52.0f };
}

Rectangle Game::UpdateButtonRect() const
{
    const Rectangle banner = UpdateBannerRect();
    return { banner.x + banner.width - 160.0f, banner.y + 8.0f, 112.0f, 36.0f };
}

Rectangle Game::UpdateCloseRect() const
{
    const Rectangle banner = UpdateBannerRect();
    return { banner.x + banner.width - 42.0f, banner.y + 10.0f, 32.0f, 32.0f };
}

void Game::DrawUpdateBanner() const
{
    if (!updateAvailable || updateClosed) return;
    const Color green = { 112, 214, 132, 255 };
    const Rectangle banner = UpdateBannerRect();
    Ui::PanelAccent(banner, green, { 20, 30, 43, 242 });
    Ui::TextBold("Шинэ хувилбар гарлаа", (int)banner.x + 16, (int)banner.y + 8, 16, green);
    Ui::Text(InTouchMode() ? "Татаж аваад суулгана уу" : "Татаж аваад суулгана уу (хуучныг дарж суулгана)", (int)banner.x + 16,
             (int)banner.y + 29, 12, Ui::kText);
    const Rectangle button = UpdateButtonRect();
    Ui::Fill(button, green);
    Ui::TextBold("ТАТАХ", (int)(button.x + (button.width - (float)Ui::MeasureBold("ТАТАХ", 16)) * 0.5f), (int)button.y + 9, 16,
                 { 8, 24, 12, 255 });
    const Rectangle close = UpdateCloseRect();
    Ui::Fill(close, { 255, 255, 255, 30 });
    Ui::Text("x", (int)(close.x + (close.width - (float)Ui::Measure("x", 16)) * 0.5f), (int)close.y + 6, 16, Ui::kText);
}


// ---------------------------------------------------------------- Хуягт машин: суудал сонгох

bool Game::UpdateSeatChoice()
{
    if (seatChoice < 0) return false;
    const Vehicle& vehicle = seatChoice < garage.Count() ? garage.At(seatChoice) : garage.At(0);
    if (seatChoice >= garage.Count() || vehicle.wrecked || vehicle.occupied || garage.IsDriving() || gunnerVehicle >= 0 ||
        HorizontalDistance(player.Position(), vehicle.position) > SpecFor(vehicle.type).radius + 4.0f || !player.IsAlive())
    {
        seatChoice = -1;
        return false;
    }
    if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_BACK) || IsKeyPressed(KEY_F))
    {
        seatChoice = -1; // болих
        return true;
    }
    if (options.screenshotPath && options.seat > 0)
    {
        ChooseSeat(options.seat == 1); // туршилт (--seat)
        return true;
    }
    const bool tapped = InMousePressed(MOUSE_BUTTON_LEFT);
    const Vector2 pointer = InPointer();
    if (IsKeyPressed(KEY_ONE) || (tapped && CheckCollisionPointRec(pointer, SeatChoiceButton(0)))) ChooseSeat(true);
    else if (IsKeyPressed(KEY_TWO) || (tapped && CheckCollisionPointRec(pointer, SeatChoiceButton(1)))) ChooseSeat(false);
    return true;
}

void Game::ChooseSeat(bool driver)
{
    const int index = seatChoice;
    seatChoice = -1;
    std::vector<Soldier>& all = squad.All();
    if (driver)
    {
        // Тоглогч жолоодно: ойрын багийн гишүүн дэргэд нь гүйж ирээд дээврийн пулемётод сууна (carGunner)
        garage.ClearRemote(index);
        garage.Mount(index);
        SetNotice("ХУЯГТ МАШИН: та жолоодно — ойрын цэрэг пулемётод сууна", 3.0f);
        Audio::Announce("armor_drive");
        return;
    }
    // Тоглогч буудагч: хамгийн ойрын багийн гишүүн жолоодож, ойрын зомбинууд руу явна
    int best = -1;
    float bestDistance = 80.0f;
    for (size_t i = 0; i < all.size(); ++i)
    {
        const Soldier& soldier = all[i];
        if (!soldier.alive || soldier.downed || soldier.member < 0 || soldier.guestTeam || soldier.holding || soldier.riding >= 0) continue;
        const float d = HorizontalDistance(soldier.mover.position, garage.At(index).position);
        if (d < bestDistance)
        {
            bestDistance = d;
            best = (int)i;
        }
    }
    if (best < 0)
    {
        SetNotice("Жолоодох цэрэг ойролцоо алга — жолоочоор сууна уу", 3.0f);
        Audio::Announce("armor_no_driver");
        return;
    }
    TraceLog(LOG_INFO, "VEHICLES: armored %d, player is the gunner, member %d drives", index, all[(size_t)best].member);
    garage.ClearRemote(index);
    gunnerVehicle = index;
    carDriver = best;
    carGunner = -1;
    driverStuck = driverReverse = 0.0f;
    camera.SetView(garage.At(index).heading, 0.25f);
    SetNotice(std::string("ХУЯГТ МАШИН: та пулемётод — ") + TeamMemberName(all[(size_t)best].member) +
              " жолоодож ойрын зомби руу явна. Буух: F", 3.5f);
    Audio::Announce(TextFormat("armor_gunner_%d", std::clamp(all[(size_t)best].member, 0, 2)));
}

Rectangle Game::SeatChoiceButton(int index) const
{
    const float width = 240.0f, gap = 20.0f;
    const float left = (float)ViewWidth() * 0.5f - width - gap * 0.5f;
    return { left + (float)index * (width + gap), (float)ViewHeight() * 0.5f - 10.0f, width, 64.0f };
}

void Game::DrawSeatChoice() const
{
    if (seatChoice < 0) return;
    const Rectangle first = SeatChoiceButton(0), second = SeatChoiceButton(1);
    const Rectangle panel = { first.x - 24.0f, first.y - 70.0f, second.x + second.width - first.x + 48.0f, first.height + 110.0f };
    Ui::PanelAccent(panel, Ui::kAccent, { 20, 30, 43, 240 });
    const char* title = "ХУЯГТ МАШИН — хаана суух вэ?";
    Ui::TextBold(title, (int)(panel.x + (panel.width - (float)Ui::MeasureBold(title, 20)) * 0.5f), (int)panel.y + 18, 20, Ui::kText);
    static const char* const labels[2] = { "ЖОЛООЧ", "БУУДАГЧ" };
    static const char* const notes[2] = { "AI цэрэг пулемётод сууна", "AI цэрэг жолоодож зомби руу явна" };
    for (int i = 0; i < 2; ++i)
    {
        const Rectangle r = SeatChoiceButton(i);
        Ui::Fill(r, i == 0 ? Color{ 255, 255, 255, 26 } : Fade(Ui::kAccent, 0.9f));
        Ui::Outline(r, Ui::kAccent, 1.5f, 10.0f);
        const Color ink = i == 0 ? Ui::kText : Color{ 20, 16, 8, 255 };
        const char* label = InTouchMode() ? labels[i] : TextFormat("%d  %s", i + 1, labels[i]);
        Ui::TextBold(label, (int)(r.x + (r.width - (float)Ui::MeasureBold(label, 20)) * 0.5f), (int)r.y + 10, 20, ink);
        Ui::Text(notes[i], (int)(r.x + (r.width - (float)Ui::Measure(notes[i], 12)) * 0.5f), (int)r.y + 40, 12, ink);
    }
    if (!InTouchMode())
    {
        const char* hint = "1 / 2 — сонгох, F эсвэл Esc — болих";
        Ui::Text(hint, (int)(panel.x + (panel.width - (float)Ui::Measure(hint, 13)) * 0.5f), (int)(panel.y + panel.height) - 22, 13, Ui::kTextDim);
    }
}
