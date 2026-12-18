// iOS-ийн жижиг ялгаанууд (Platform.h): хадгалах хавтас, HTTP, холбоос нээх, төхөөрөмжийн дугаар.
// Objective-C++ (Foundation, UIKit); тоглоомын бусад код C++ хэвээр.
#include "Platform.h"

#import <Foundation/Foundation.h>
#import <StoreKit/StoreKit.h>
#import <UIKit/UIKit.h>

#include <dispatch/dispatch.h>
#include <stdlib.h>

#include <GLES3/gl3.h>
#include "SDL.h"
#include "SDL_syswm.h"

// raylib (rlgl.h, ios/IosLibraries.cmake) render texture-ээс буцахдаа 0-ийн оронд үүнийг холбоно
extern "C"
{
    unsigned int zmDefaultFramebuffer = 0;
}

static SDL_Window* zmWindow = nullptr;
static GLuint zmColorbuffer = 0; // SDL-ийн цонхны renderbuffer: дэлгэц рүү илгээхэд заавал холбоотой байна

static NSString* DescribeView(UIView* view)
{
    if (!view) return @"(nil)";
    return [NSString stringWithFormat:@"%@ frame %@ hidden %d alpha %.2f layer %@ opaque %d", NSStringFromClass(view.class),
                                      NSStringFromCGRect(view.frame), view.hidden, view.alpha,
                                      NSStringFromClass(view.layer.class), view.layer.opaque];
}

// Дэлгэц рүү илгээхийн өмнө (raylib SwapScreenBuffer, ios/IosLibraries.cmake). SDL-ийн presentRenderbuffer нь ЯГ ОДОО
// холбогдсон renderbuffer-ийг гаргадаг (SDL_syswm.h: "must be bound when SDL_GL_SwapWindow is called"), харин raylib
// LoadRenderTexture бүрд 0-ийг холбож үлдээдэг -> GL_INVALID_OPERATION, дэлгэц хар. Тиймээс кадр бүр буцааж холбоно.
extern "C" void zmBeforeSwap(void)
{
    if (!zmWindow) return;
    GLint previous = 0;
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &previous);
    glBindFramebuffer(GL_FRAMEBUFFER, zmDefaultFramebuffer);
    glBindRenderbuffer(GL_RENDERBUFFER, zmColorbuffer);

    // Оношлогоо (зөвхөн ZM_PROBE үед, симуляторын шалгалт): хэдэн кадрт пиксел, GL-ийн төлөв, UIKit-ийг логлоно
    static const bool probe = getenv("ZM_PROBE") != nullptr;
    if (!probe) return;
    static int frame = 0;
    ++frame;
    if (frame != 1 && frame != 30 && frame != 120 && frame != 400 && frame != 1200) return;
    GLint bound = 0, viewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound);
    glGetIntegerv(GL_VIEWPORT, viewport);
    GLenum before = glGetError();
    glBindFramebuffer(GL_FRAMEBUFFER, zmDefaultFramebuffer);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    GLint rbw = 0, rbh = 0;
    glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &rbw);
    glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_HEIGHT, &rbh);
    int w = 0, h = 0;
    if (zmWindow) SDL_GL_GetDrawableSize(zmWindow, &w, &h);
    NSMutableString* pixels = [NSMutableString string];
    const float spots[5][2] = {{0.5f, 0.5f}, {0.1f, 0.1f}, {0.9f, 0.1f}, {0.1f, 0.9f}, {0.9f, 0.9f}};
    for (const auto& s : spots)
    {
        unsigned char p[4] = {0, 0, 0, 0};
        glReadPixels((int)(s[0] * w), (int)(s[1] * h), 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
        [pixels appendFormat:@" (%d,%d,%d,%d)", p[0], p[1], p[2], p[3]];
    }
    GLenum after = glGetError();
    glBindFramebuffer(GL_FRAMEBUFFER, bound);
    NSLog(@"ZM probe frame %d: bound %d default %u status 0x%x viewport %d,%d %dx%d drawable %dx%d glErr 0x%x/0x%x "
          @"renderbuffer %d -> %u (%dx%d) pixels%@",
          frame, bound, zmDefaultFramebuffer, status, viewport[0], viewport[1], viewport[2], viewport[3], w, h, before,
          after, previous, zmColorbuffer, rbw, rbh, pixels);
    if (frame == 1 || frame == 400)
    {
        SDL_SysWMinfo info;
        SDL_VERSION(&info.version);
        if (zmWindow && SDL_GetWindowWMInfo(zmWindow, &info) && info.subsystem == SDL_SYSWM_UIKIT)
        {
            UIWindow* win = info.info.uikit.window;
            NSLog(@"ZM probe window %@ frame %@ hidden %d key %d level %.0f scene %@ windows %lu",
                  NSStringFromClass(win.class), NSStringFromCGRect(win.frame), win.hidden, win.isKeyWindow,
                  win.windowLevel, win.windowScene ? @"yes" : @"no", (unsigned long)UIApplication.sharedApplication.windows.count);
            NSLog(@"ZM probe root %@ view %@", NSStringFromClass(win.rootViewController.class),
                  DescribeView(win.rootViewController.view));
            for (UIView* sub in win.subviews) NSLog(@"ZM probe subview %@", DescribeView(sub));
            for (UIWindow* other in UIApplication.sharedApplication.windows)
                NSLog(@"ZM probe app window %@ frame %@ hidden %d key %d", NSStringFromClass(other.class),
                      NSStringFromCGRect(other.frame), other.hidden, other.isKeyWindow);
        }
    }
}

void IosUseWindowFramebuffer(void* window)
{
    // SDL цонхны view-ийн framebuffer-ийг (UIKit) өгдөг; эс бөгөөс одоо холбогдсон нь (SDL контекст үүсгэхдээ холбоно)
    GLint bound = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound);
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (window && SDL_GetWindowWMInfo((SDL_Window*)window, &info) && info.subsystem == SDL_SYSWM_UIKIT &&
        info.info.uikit.framebuffer != 0)
    {
        zmDefaultFramebuffer = info.info.uikit.framebuffer;
        zmColorbuffer = info.info.uikit.colorbuffer;
    }
    else
    {
        zmDefaultFramebuffer = (unsigned int)bound;
        GLint color = 0;
        glGetIntegerv(GL_RENDERBUFFER_BINDING, &color); // InitWindow-ийн дараа SDL-ийнх холбоотой хэвээр
        zmColorbuffer = (GLuint)color;
    }
    zmWindow = (SDL_Window*)window;
    glBindFramebuffer(GL_FRAMEBUFFER, zmDefaultFramebuffer);
    NSLog(@"ZombieMongolia: window framebuffer %u (bound %d), renderbuffer %u", zmDefaultFramebuffer, bound, zmColorbuffer);
}

std::string IosDataPath()
{
    // Апп-ын Documents хавтас: апп устгах хүртэл хадгалагдана, iCloud-ийн нөөцөд орно (хадгалалт, данс)
    @autoreleasepool
    {
        NSArray<NSString*>* paths = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
        NSString* folder = paths.firstObject ?: NSTemporaryDirectory();
        return std::string(folder.UTF8String);
    }
}

bool IosHttp(const std::string& method, const std::string& url, const std::string& body, const std::string& token,
             int& status, std::string& response)
{
    status = 0;
    response.clear();
    @autoreleasepool
    {
        NSURL* address = [NSURL URLWithString:[NSString stringWithUTF8String:url.c_str()]];
        if (!address) return false;
        NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:address
                                                               cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                                                           timeoutInterval:20.0];
        request.HTTPMethod = [NSString stringWithUTF8String:method.c_str()];
        [request setValue:@"application/json" forHTTPHeaderField:@"Content-Type"];
        if (!token.empty())
        {
            [request setValue:[NSString stringWithFormat:@"Bearer %s", token.c_str()] forHTTPHeaderField:@"Authorization"];
        }
        if (!body.empty()) request.HTTPBody = [NSData dataWithBytes:body.data() length:body.size()];

        // Хүсэлт бүр өөрийн урсгал дээр (Online::Send): хариу иртэл хүлээнэ
        dispatch_semaphore_t finished = dispatch_semaphore_create(0);
        __block int code = 0;
        __block std::string received;
        NSURLSessionDataTask* task = [NSURLSession.sharedSession
            dataTaskWithRequest:request
              completionHandler:^(NSData* data, NSURLResponse* reply, NSError* error) {
                  if (!error && [reply isKindOfClass:[NSHTTPURLResponse class]])
                  {
                      code = (int)((NSHTTPURLResponse*)reply).statusCode;
                      if (data) received.assign((const char*)data.bytes, data.length);
                  }
                  dispatch_semaphore_signal(finished);
              }];
        [task resume];
        dispatch_semaphore_wait(finished, DISPATCH_TIME_FOREVER);
        status = code;
        response = std::move(received);
        return code != 0;
    }
}

void IosOpenUrl(const std::string& url)
{
    NSString* text = [NSString stringWithUTF8String:url.c_str()];
    dispatch_async(dispatch_get_main_queue(), ^{
        NSURL* address = [NSURL URLWithString:text];
        if (address) [UIApplication.sharedApplication openURL:address options:@{} completionHandler:nil];
    });
}

std::string IosVendorId()
{
    @autoreleasepool
    {
        NSUUID* vendor = UIDevice.currentDevice.identifierForVendor;
        return vendor ? std::string(vendor.UUIDString.UTF8String) : std::string();
    }
}

// Хэл сонгоход (src/Lang.cpp): "<App Store-ийн улс> <төхөөрөмжийн бүс> <цагийн бүс> <хэл>", жишээ нь
// "MNG MN Asia/Ulaanbaatar mn". Мэдэгдэхгүй нь "-". App Store-ийн улс (SKStorefront) хамгийн найдвартай:
// тоглогч аль улсын App Store-оос татсан.
std::string IosRegionInfo()
{
    @autoreleasepool
    {
        NSString* store = nil;
        if (@available(iOS 13.0, *)) store = SKPaymentQueue.defaultQueue.storefront.countryCode;
        NSLocale* locale = NSLocale.currentLocale;
        NSString* country = [locale objectForKey:NSLocaleCountryCode];
        NSString* zone = NSTimeZone.localTimeZone.name;
        NSString* language = NSLocale.preferredLanguages.firstObject;
        if (language.length > 2) language = [language substringToIndex:2];
        auto text = [](NSString* value) { return std::string(value.length ? value.UTF8String : "-"); };
        return text(store) + " " + text(country) + " " + text(zone) + " " + text(language);
    }
}
