#import <Cocoa/Cocoa.h>
#import <Carbon/Carbon.h>

#include "config.hpp"
#include "languages.hpp"
#include "translate_client.hpp"
#include "updater.hpp"
#include "version.hpp"

#include <atomic>
#include <string>
#include <thread>

namespace {

NSColor* rgb_color(int r, int g, int b) {
    return [NSColor colorWithSRGBRed:r / 255.0 green:g / 255.0 blue:b / 255.0 alpha:1.0];
}

void send_cmd_key(CGKeyCode keycode) {
    CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    CGEventRef down = CGEventCreateKeyboardEvent(src, keycode, true);
    CGEventRef up = CGEventCreateKeyboardEvent(src, keycode, false);
    CGEventSetFlags(down, kCGEventFlagMaskCommand);
    CGEventSetFlags(up, kCGEventFlagMaskCommand);
    CGEventPost(kCGHIDEventTap, down);
    CGEventPost(kCGHIDEventTap, up);
    CFRelease(down);
    CFRelease(up);
    CFRelease(src);
}

UInt32 ascii_to_mac_keycode(unsigned int vk) {
    switch (vk) {
        case 'A': return kVK_ANSI_A; case 'B': return kVK_ANSI_B; case 'C': return kVK_ANSI_C;
        case 'D': return kVK_ANSI_D; case 'E': return kVK_ANSI_E; case 'F': return kVK_ANSI_F;
        case 'G': return kVK_ANSI_G; case 'H': return kVK_ANSI_H; case 'I': return kVK_ANSI_I;
        case 'J': return kVK_ANSI_J; case 'K': return kVK_ANSI_K; case 'L': return kVK_ANSI_L;
        case 'M': return kVK_ANSI_M; case 'N': return kVK_ANSI_N; case 'O': return kVK_ANSI_O;
        case 'P': return kVK_ANSI_P; case 'Q': return kVK_ANSI_Q; case 'R': return kVK_ANSI_R;
        case 'S': return kVK_ANSI_S; case 'T': return kVK_ANSI_T; case 'U': return kVK_ANSI_U;
        case 'V': return kVK_ANSI_V; case 'W': return kVK_ANSI_W; case 'X': return kVK_ANSI_X;
        case 'Y': return kVK_ANSI_Y; case 'Z': return kVK_ANSI_Z;
        default: return kVK_ANSI_T;
    }
}

unsigned int parse_key_char(NSString* s, unsigned int fallback) {
    if (!s || s.length == 0) return fallback;
    unichar c = [[s uppercaseString] characterAtIndex:0];
    if (c >= 'A' && c <= 'Z') return static_cast<unsigned int>(c);
    return fallback;
}

} // namespace

@interface MeTranslateAppDelegate : NSObject <NSApplicationDelegate, NSTextViewDelegate> {
    NSStatusItem* statusItem;
    NSPanel* panel;
    NSPopUpButton* srcPopup;
    NSPopUpButton* dstPopup;
    NSTextView* inputView;
    NSTextView* outputView;
    NSTextField* statusLabel;
    NSTimer* debounceTimer;
    EventHotKeyRef hkRefs[3];

    std::filesystem::path configPath;
    mt::AppConfig config;
    mt::TranslateClient client;
    std::atomic<uint64_t> generation;
}
- (void)showPanel:(BOOL)focusInput;
- (void)translateSelection;
- (void)swapLanguages;
- (void)startTranslation;
- (void)openSettings;
- (void)checkUpdates;
@end

static MeTranslateAppDelegate* g_delegate = nil;

static OSStatus hotkey_handler(EventHandlerCallRef, EventRef event, void*) {
    EventHotKeyID hk_id{};
    GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, nullptr, sizeof(hk_id), nullptr, &hk_id);
    if (!g_delegate) return noErr;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (hk_id.id == 1) [g_delegate translateSelection];
        else if (hk_id.id == 2) [g_delegate showPanel:YES];
        else if (hk_id.id == 3) [g_delegate swapLanguages];
    });
    return noErr;
}

@implementation MeTranslateAppDelegate

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    (void)notification;
    g_delegate = self;
    generation.store(0);
    configPath = mt::default_config_path();
    config = mt::load_config(configPath);

    [NSApp setAppearance:[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua]];

    statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    statusItem.button.title = @"MT";

    NSMenu* menu = [[NSMenu alloc] init];
    [menu addItemWithTitle:@"Open Me Translate" action:@selector(menuOpen) keyEquivalent:@""];
    [menu addItemWithTitle:@"Swap Languages" action:@selector(swapLanguages) keyEquivalent:@""];
    [menu addItem:[NSMenuItem separatorItem]];
    [menu addItemWithTitle:@"Settings..." action:@selector(openSettings) keyEquivalent:@","];
    [menu addItemWithTitle:@"Check for Updates" action:@selector(checkUpdates) keyEquivalent:@""];
    [menu addItemWithTitle:@"Quit Me Translate" action:@selector(terminate:) keyEquivalent:@"q"];
    statusItem.menu = menu;

    [self buildPanel];
    [self registerHotkeys];
    [self menuOpen];

    if (config.auto_check_updates && !config.update_repo.empty()) {
        [self checkUpdates];
    }
}

- (void)buildPanel {
    NSRect frame = NSMakeRect(200, 200, 540, 420);
    panel = [[NSPanel alloc] initWithContentRect:frame
                                       styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
                                         backing:NSBackingStoreBuffered
                                           defer:NO];
    panel.title = @"Me Translate";
    panel.level = NSFloatingWindowLevel;
    panel.backgroundColor = rgb_color(0x11, 0x12, 0x14);
    panel.titlebarAppearsTransparent = YES;

    NSView* root = panel.contentView;
    root.wantsLayer = YES;
    root.layer.backgroundColor = rgb_color(0x11, 0x12, 0x14).CGColor;

    srcPopup = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(16, 372, 214, 28) pullsDown:NO];
    dstPopup = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(284, 372, 240, 28) pullsDown:NO];
    for (const auto& lang : mt::supported_languages()) {
        NSString* title = [NSString stringWithUTF8String:(std::string(lang.name) + " · " + lang.bcp47).c_str()];
        [srcPopup addItemWithTitle:title];
        [dstPopup addItemWithTitle:title];
    }
    srcPopup.target = self;
    srcPopup.action = @selector(langChanged);
    dstPopup.target = self;
    dstPopup.action = @selector(langChanged);
    [self syncPopups];

    NSButton* swapBtn = [NSButton buttonWithTitle:@"⇄" target:self action:@selector(swapLanguages)];
    swapBtn.frame = NSMakeRect(238, 372, 38, 28);

    NSScrollView* inScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(16, 212, 508, 148)];
    inScroll.hasVerticalScroller = NO;
    inScroll.wantsLayer = YES;
    inScroll.layer.cornerRadius = 8.0;
    inScroll.layer.borderWidth = 1.0;
    inScroll.layer.borderColor = rgb_color(0x27, 0x2B, 0x31).CGColor;
    inputView = [[NSTextView alloc] initWithFrame:inScroll.bounds];
    inputView.backgroundColor = rgb_color(0x18, 0x1A, 0x1D);
    inputView.textColor = rgb_color(0xEA, 0xEC, 0xEF);
    inputView.font = [NSFont systemFontOfSize:14.0];
    inputView.delegate = self;
    inScroll.documentView = inputView;

    NSScrollView* outScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(16, 54, 508, 146)];
    outScroll.hasVerticalScroller = NO;
    outScroll.wantsLayer = YES;
    outScroll.layer.cornerRadius = 8.0;
    outScroll.layer.borderWidth = 1.0;
    outScroll.layer.borderColor = rgb_color(0x27, 0x2B, 0x31).CGColor;
    outputView = [[NSTextView alloc] initWithFrame:outScroll.bounds];
    outputView.backgroundColor = rgb_color(0x18, 0x1A, 0x1D);
    outputView.textColor = rgb_color(0xEA, 0xEC, 0xEF);
    outputView.font = [NSFont systemFontOfSize:14.0];
    outputView.editable = NO;
    outScroll.documentView = outputView;

    statusLabel = [NSTextField labelWithString:@"Ready · Cmd+Opt+T"];
    statusLabel.frame = NSMakeRect(16, 16, 260, 22);
    statusLabel.textColor = rgb_color(0x66, 0x6E, 0x7A);
    statusLabel.font = [NSFont systemFontOfSize:12.0];

    NSButton* copySrcBtn = [NSButton buttonWithTitle:@"Copy Src" target:self action:@selector(copySource)];
    copySrcBtn.frame = NSMakeRect(284, 14, 76, 28);
    NSButton* copyDstBtn = [NSButton buttonWithTitle:@"Copy" target:self action:@selector(copyOutput)];
    copyDstBtn.frame = NSMakeRect(368, 14, 68, 28);
    NSButton* replaceBtn = [NSButton buttonWithTitle:@"Replace" target:self action:@selector(replaceSelection)];
    replaceBtn.frame = NSMakeRect(444, 14, 80, 28);

    [root addSubview:srcPopup];
    [root addSubview:swapBtn];
    [root addSubview:dstPopup];
    [root addSubview:inScroll];
    [root addSubview:outScroll];
    [root addSubview:statusLabel];
    [root addSubview:copySrcBtn];
    [root addSubview:copyDstBtn];
    [root addSubview:replaceBtn];
}

- (void)registerHotkeys {
    static BOOL handlerInstalled = NO;
    if (!handlerInstalled) {
        EventTypeSpec spec{kEventClassKeyboard, kEventHotKeyPressed};
        InstallApplicationEventHandler(&hotkey_handler, 1, &spec, nullptr, nullptr);
        handlerInstalled = YES;
    }
    for (int i = 0; i < 3; ++i) {
        if (hkRefs[i]) {
            UnregisterEventHotKey(hkRefs[i]);
            hkRefs[i] = nullptr;
        }
    }
    EventHotKeyID id1{'MTRN', 1};
    EventHotKeyID id2{'MTRN', 2};
    EventHotKeyID id3{'MTRN', 3};
    RegisterEventHotKey(ascii_to_mac_keycode(config.hotkey_translate_vk), cmdKey | optionKey, id1, GetApplicationEventTarget(), 0, &hkRefs[0]);
    RegisterEventHotKey(ascii_to_mac_keycode(config.hotkey_popup_vk), cmdKey | optionKey, id2, GetApplicationEventTarget(), 0, &hkRefs[1]);
    RegisterEventHotKey(ascii_to_mac_keycode(config.hotkey_swap_vk), cmdKey | optionKey, id3, GetApplicationEventTarget(), 0, &hkRefs[2]);
}

- (void)openSettings {
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = @"Me Translate - Settings";
    alert.informativeText = @"Set your NVIDIA API key and Cmd+Opt shortcut letters (A-Z).";
    [alert addButtonWithTitle:@"Save"];
    [alert addButtonWithTitle:@"Cancel"];

    NSView* box = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 320, 110)];
    NSSecureTextField* keyField = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(0, 82, 320, 24)];
    keyField.placeholderString = @"NVIDIA API Key (nvapi-...)";
    keyField.stringValue = [NSString stringWithUTF8String:config.api_key.c_str()];

    NSTextField* trField = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 44, 96, 24)];
    trField.placeholderString = @"Translate (T)";
    trField.stringValue = [NSString stringWithFormat:@"%c", static_cast<char>(config.hotkey_translate_vk)];

    NSTextField* popField = [[NSTextField alloc] initWithFrame:NSMakeRect(112, 44, 96, 24)];
    popField.placeholderString = @"Popup (Q)";
    popField.stringValue = [NSString stringWithFormat:@"%c", static_cast<char>(config.hotkey_popup_vk)];

    NSTextField* swpField = [[NSTextField alloc] initWithFrame:NSMakeRect(224, 44, 96, 24)];
    swpField.placeholderString = @"Swap (S)";
    swpField.stringValue = [NSString stringWithFormat:@"%c", static_cast<char>(config.hotkey_swap_vk)];

    [box addSubview:keyField];
    [box addSubview:trField];
    [box addSubview:popField];
    [box addSubview:swpField];
    alert.accessoryView = box;

    if ([alert runModal] == NSAlertFirstButtonReturn) {
        if (keyField.stringValue.UTF8String) config.api_key = keyField.stringValue.UTF8String;
        config.hotkey_translate_vk = parse_key_char(trField.stringValue, config.hotkey_translate_vk);
        config.hotkey_popup_vk = parse_key_char(popField.stringValue, config.hotkey_popup_vk);
        config.hotkey_swap_vk = parse_key_char(swpField.stringValue, config.hotkey_swap_vk);
        mt::save_config(configPath, config);
        [self registerHotkeys];
        statusLabel.stringValue = @"Settings saved";
    }
}

- (void)syncPopups {
    auto langs = mt::supported_languages();
    for (size_t i = 0; i < langs.size(); ++i) {
        if (config.source_lang == langs[i].code) [srcPopup selectItemAtIndex:static_cast<NSInteger>(i)];
        if (config.target_lang == langs[i].code) [dstPopup selectItemAtIndex:static_cast<NSInteger>(i)];
    }
}

- (void)langChanged {
    auto langs = mt::supported_languages();
    NSInteger si = srcPopup.indexOfSelectedItem;
    NSInteger di = dstPopup.indexOfSelectedItem;
    if (si >= 0 && static_cast<size_t>(si) < langs.size()) config.source_lang = langs[static_cast<size_t>(si)].code;
    if (di >= 0 && static_cast<size_t>(di) < langs.size()) config.target_lang = langs[static_cast<size_t>(di)].code;
    mt::save_config(configPath, config);
    if (inputView.string.length > 0) [self startTranslation];
}

- (void)menuOpen { [self showPanel:YES]; }

- (void)showPanel:(BOOL)focusInput {
    [panel makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    if (focusInput) [panel makeFirstResponder:inputView];
}

- (void)translateSelection {
    NSPasteboard* pb = [NSPasteboard generalPasteboard];
    NSString* saved = [pb stringForType:NSPasteboardTypeString];
    NSInteger before = pb.changeCount;
    send_cmd_key(kVK_ANSI_C);

    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 120 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        [self showPanel:NO];
        if (pb.changeCount != before) {
            NSString* captured = [pb stringForType:NSPasteboardTypeString];
            if (saved) {
                [pb clearContents];
                [pb setString:saved forType:NSPasteboardTypeString];
            }
            if (captured.length > 0) {
                inputView.string = captured;
                [self startTranslation];
                return;
            }
        }
        statusLabel.stringValue = @"Grant Accessibility permission or type text";
    });
}

- (void)swapLanguages {
    std::swap(config.source_lang, config.target_lang);
    [self syncPopups];
    mt::save_config(configPath, config);
    if (outputView.string.length > 0) {
        inputView.string = outputView.string;
        outputView.string = @"";
    }
    if (inputView.string.length > 0) [self startTranslation];
}

- (void)copySource {
    if (inputView.string.length == 0) return;
    NSPasteboard* pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    [pb setString:inputView.string forType:NSPasteboardTypeString];
    statusLabel.stringValue = @"Source copied";
}

- (void)copyOutput {
    if (outputView.string.length == 0) return;
    NSPasteboard* pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    [pb setString:outputView.string forType:NSPasteboardTypeString];
    statusLabel.stringValue = @"Translation copied";
}

- (void)replaceSelection {
    if (outputView.string.length == 0) return;
    [self copyOutput];
    [panel orderOut:nil];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 80 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        send_cmd_key(kVK_ANSI_V);
    });
}

- (void)textDidChange:(NSNotification*)notification {
    (void)notification;
    if (!config.auto_translate_on_type) return;
    [debounceTimer invalidate];
    debounceTimer = [NSTimer scheduledTimerWithTimeInterval:(config.auto_translate_delay_ms / 1000.0)
                                                     target:self
                                                   selector:@selector(startTranslation)
                                                   userInfo:nil
                                                    repeats:NO];
}

- (void)startTranslation {
    std::string text = inputView.string.UTF8String ? inputView.string.UTF8String : "";
    if (text.empty()) {
        outputView.string = @"";
        statusLabel.stringValue = @"Ready · Cmd+Opt+T";
        return;
    }

    const uint64_t gen = generation.fetch_add(1) + 1;
    client.cancel();
    outputView.string = @"";
    statusLabel.stringValue = @"Translating";

    mt::AppConfig cfg_copy = config;
    std::thread([self, cfg_copy, text, gen]() {
        mt::TranslateCallbacks cbs;
        cbs.on_delta = [self, gen](std::string_view d) {
            std::string chunk(d);
            dispatch_async(dispatch_get_main_queue(), ^{
                if (generation.load() != gen) return;
                NSString* s = [NSString stringWithUTF8String:chunk.c_str()];
                if (s) outputView.string = [outputView.string stringByAppendingString:s];
            });
        };
        mt::TranslateResult res = client.translate(cfg_copy, text, cbs);
        dispatch_async(dispatch_get_main_queue(), ^{
            if (generation.load() != gen) return;
            if (res.ok) {
                outputView.string = [NSString stringWithUTF8String:res.translated_utf8.c_str()];
                std::string st = res.from_cache
                    ? "Cached · 0 ms"
                    : (std::to_string(res.first_token_ms) + " ms TTFT · " + std::to_string(res.elapsed_ms) + " ms");
                statusLabel.stringValue = [NSString stringWithUTF8String:st.c_str()];
            } else if (!res.cancelled) {
                statusLabel.stringValue = [NSString stringWithUTF8String:res.error_message.c_str()];
            }
        });
    }).detach();
}

- (void)checkUpdates {
    std::string repo = config.update_repo;
    std::thread([self, repo]() {
        auto res = mt::check_for_updates(repo, mt::kAppVersion);
        dispatch_async(dispatch_get_main_queue(), ^{
            if (res.ok && res.update_available) {
                std::string msg = "Update v" + res.latest.version + " available";
                statusLabel.stringValue = [NSString stringWithUTF8String:msg.c_str()];
                const std::string& url = res.latest.asset_url.empty() ? res.latest.html_url : res.latest.asset_url;
                if (!url.empty()) {
                    [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:[NSString stringWithUTF8String:url.c_str()]]];
                }
            } else if (res.ok) {
                statusLabel.stringValue = [NSString stringWithUTF8String:(std::string("Up to date · v") + mt::kAppVersion).c_str()];
            } else {
                statusLabel.stringValue = [NSString stringWithUTF8String:res.error_message.c_str()];
            }
        });
    }).detach();
}

@end

int main(int argc, const char* argv[]) {
    (void)argc;
    (void)argv;
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        MeTranslateAppDelegate* delegate = [[MeTranslateAppDelegate alloc] init];
        app.delegate = delegate;
        [app run];
    }
    return 0;
}
