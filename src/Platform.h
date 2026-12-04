#pragma once

#include <string>

#if defined(ZM_IOS)
// iOS (src/PlatformIos.mm): апп-ын бичих эрхтэй хавтас (Documents), HTTP (NSURLSession), холбоос нээх,
// төхөөрөмжийн дугаар (identifierForVendor). Утасны гарын оронд тоглоомын дэлгэцийн гар (Account.cpp).
std::string IosDataPath();
// Хүлээж буй урсгалаас (Online-ийн хүсэлтийн thread) дуудна: хариу иртэл блоклоно. status = 0: сүлжээгүй
bool IosHttp(const std::string& method, const std::string& url, const std::string& body, const std::string& token,
             int& status, std::string& response);
void IosOpenUrl(const std::string& url);
std::string IosVendorId();
// InitWindow-ийн дараа: SDL-ийн цонхны framebuffer-ийг (0 биш) raylib-д өгнө (ios/IosLibraries.cmake). window: GetWindowHandle()
void IosUseWindowFramebuffer(void* window);
#endif

// Хөтөч (WebAssembly) дээр ажиллахад хэрэгтэй жижиг ялгаанууд.
// Хөтөч дотор үндсэн урсгал frame бүрийн дараа удирдлагыг хөтчид буцааж байж зураг дэлгэцэнд гарна
// (-sASYNCIFY). raylib-ийн WindowShouldClose нь хөтөч дээр үргэлж 16 мс унтдаг тул оронд нь эдгээрийг хэрэглэнэ.

// Цонхыг хаах хүсэлт ирсэн эсэх (хөтөч дээр хэзээ ч үгүй).
bool AppShouldClose();

// EndDrawing-ийн дараа: хөтөч дээр дараагийн requestAnimationFrame хүртэл хүлээнэ; бусад платформд юу ч хийхгүй.
void FrameYield();

// Мэдрэгчтэй дэлгэц (хөтөч): үндсэн оролт нь хуруу эсэх (утас, таблет). Бусад платформд false.
bool WebIsTouchDevice();

// Хөтөч: одоо дэлгэцэд хүрч буй хуруунууд (дэлгэцийн пикселээр, GetScreenWidth/Height-тэй ижил).
// raylib-ийн вэб давхарга өргөсөн хурууг жагсаалтад үлдээдэг тул хөтчийн event.touches-ийг шууд уншина.
// capacity = 0 бол зөвхөн тоог буцаана. Бусад платформд 0.
int WebReadTouches(float* xy, int* ids, int capacity);

// Хөтөч: хуудасны ачааллын дэлгэцийг (web/shell.html) нууна; тоглоомын эхлэлийн дэлгэц түүнийг орлоно.
void WebHideLoader();

// Хөтөч: эхэнд нэг удаа ачаалсан файлуудыг (загвар, текстур, дуу) хуудасны санах ойгоос чөлөөлнө.
// Дараа нь уншигддаг жижиг файлууд (HUD, газрын зургийн икон, дэвсгэр, хотын газрын зураг) үлдэнэ. world = false
// бол унаа, мод, торхны файлууд (ар талд ирсэн "world" багц, хараахан ачаалаагүй) ч үлдэнэ. Бусад платформд юу ч хийхгүй.
void WebReleaseLoadedAssets(bool world = false);

// Хөтөч: файлын багцыг (tools/pack_web.py: "world" — унаа, мод, торх; "city/p05" — аймгийн төвийн газрын зураг)
// татаж эхлүүлээд (аль хэдийн эхэлсэн бол үргэлжлүүлнэ) явцыг буцаана: 0..999 татаж байна (промилл), 1000 бэлэн
// (эсвэл ийм багц байхгүй), -1 сүлжээний алдаа (дахин оролдож байна). Бусад платформд үргэлж 1000.
int WebPackStatus(const char* name);

// Зургийн файл: <нэр>.png байхгүй бол <нэр>.jpg (хөтчийн build том текстуруудыг JPG болгож багасгадаг,
// tools/pack_web.py). Аль нь ч байхгүй бол png замыг өөрчлөхгүй буцаана.
std::string ImageFile(const std::string& pngPath);

// Хөтөч: WebAssembly санах ойн хэмжээ (MB); бусад платформд 0.
int WebHeapMegabytes();

// Хөтөч: эхлэлийн дэлгэц дууссан (тоглоом бэлэн) — хуудас "ТОГЛОХ" товч гаргаж, дарахад бүтэн дэлгэц болгоно.
void WebLoadingFinished();

// Хөтөч: хулганы түгжээ (pointer lock) сүүлд асуухаас хойш алдагдсан бол true (tab солих, ESC г.м.).
// Бусад платформд үргэлж false.
bool WebPointerLockLost();

// Хөтөч: хэрэглэгчээс тоо асууна (prompt цонх). Цуцалсан эсвэл тоо биш бол 0. Бусад платформд 0.
int WebPromptNumber(const char* message);

// Хөтөч (утас): утасны өөрийн гараар бичих. Тоглоомын талбар бүрийн дээр үл үзэгдэх жинхэнэ <input> байрлана:
// хуруу шууд түүн дээр буудаг тул гар бүх хөтөч (iPhone-ий Safari ч) дээр нээгдэнэ, бичсэнийг тоглоомын талбар
// харуулна. Байрлал нь харагдацын координатаар. kind: 0 текст, 1 утасны дугаар, 2 нууц үг, 3 тоо, 4 урт текст (чат). next: гарын Enter-ээр
// шилжих талбарын slot (-1 = илгээх). value-г зөвхөн тухайн <input> идэвхгүй үед хуулна.
void WebFieldPlace(int slot, float x, float y, float width, float height, int kind, int next, const char* value);
void WebFieldsEnd(); // энэ frame-д байрлуулаагүй талбаруудыг нууна (Draw-ийн төгсгөлд)
// Идэвхтэй (гар нээлттэй) талбарын slot, -1 = алга. buffer-т утгыг нь хуулна; enter = сүүлийн талбарт Enter дарсан.
int WebFieldPoll(char* buffer, int capacity, bool& enter);
void WebFieldBlur(); // гарыг хаана
// Android: утасны өөрийн гарыг (android/java/.../GameActivity.java) үг таамаглахгүй горимоор нээнэ. Хөтчөөс ялгаатай нь
// талбарт хуруу хүрэхэд тоглоом өөрөө дуудна; дараа нь WebFieldPoll, WebFieldBlur, WebVisibleFraction хөтөчтэй ижил.
// Бусад платформд юу ч хийхгүй.
void NativeFieldOpen(int slot, int kind, int next, const char* value);
// Хөтөч: утасны гар нээгдсэн үед дэлгэцийн харагдах хэсэг (0..1, дээрээс). Бусад платформд 1.
float WebVisibleFraction();

// Видео картын нэр (OpenGL драйвер; хөтөч дээр WebGL-ийн бодит нэр, мэдэгдэхгүй бол хоосон) ба процессорын
// логик цөмийн тоо: графикийг төхөөрөмжид тааруулж сонгоход (InitWindow-ийн дараа дуудна).
const char* GpuName();
int CpuCores();

// Хадгалалтын файлыг хөтчийн localStorage-тэй тааруулна (бусад платформд юу ч хийхгүй).
void WebRestoreFile(const char* path); // localStorage -> файл (уншихаас өмнө)
void WebPersistFile(const char* path); // файл -> localStorage (бичсэний дараа)

// Хөтчийн табын sessionStorage (хуудсыг refresh хийхэд үлдэнэ, таб хаахад арилна); бусад платформд юу ч хийхгүй.
void WebSessionStore(const char* key, const char* value); // хоосон value бол устгана
std::string WebSessionLoad(const char* key);
// Хөтөч: одоогийн цаг (Unix, миллисекунд; хуудас дахин ачаалагдсан ч үргэлжилнэ); бусад платформд 0.
double WebNowMs();
