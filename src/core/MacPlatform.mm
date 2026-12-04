#include "MacPlatform.h"
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>
#include <algorithm>

namespace MipsyncEngine::MacPlatform {

std::string OpenFileDialog() {
    @autoreleasepool {
        NSWindow* owner = [NSApp keyWindow];
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        std::string result;
        if ([panel runModal] == NSModalResponseOK) {
            NSString* path = panel.URL.path;
            if (NSString* executable = [NSBundle bundleWithURL:panel.URL].executablePath)
                path = executable;
            result = path.fileSystemRepresentation;
        }
        [owner makeKeyAndOrderFront:nil];
        return result;
    }
}

void SetDockIcon(const std::filesystem::path& image) {
    @autoreleasepool {
        NSString* path = [NSString stringWithUTF8String:image.c_str()];
        if (NSImage* icon = [[NSImage alloc] initWithContentsOfFile:path]) {
            [NSApp setApplicationIconImage:icon];
            [icon release];
        }
    }
}

namespace {

struct ImeInput {
    NSInteger windowNumber = 0;
    unsigned int id = 0;
    NSRect rectInWindow = NSZeroRect;
    bool drawnThisFrame = false;
    ImeComposition composition;
    NSRange markedRange = {NSNotFound, 0};
    NSRange selectedRange = {NSNotFound, 0};
};

ImeInput s_Input;
bool s_ImeInstalled = false;

void (*s_SetMarkedText)(NSView*, SEL, id, NSRange, NSRange);
void (*s_UnmarkText)(NSView*, SEL);
void (*s_InsertText)(NSView*, SEL, id, NSRange);
void (*s_KeyDown)(NSView*, SEL, NSEvent*);
void (*s_MouseDown)(NSView*, SEL, NSEvent*);
NSRange (*s_MarkedRange)(NSView*, SEL);
NSRange (*s_SelectedRange)(NSView*, SEL);
NSRect (*s_FirstRect)(NSView*, SEL, NSRange, NSRangePointer);

bool IsInputView(NSView* view) {
    NSWindow* window = [view window];
    return s_Input.id != 0 && [window isKeyWindow] && [window windowNumber] == s_Input.windowNumber;
}

void ClearComposition() {
    s_Input.composition = {};
    s_Input.markedRange = {NSNotFound, 0};
    s_Input.selectedRange = {NSNotFound, 0};
}

void CancelComposition(NSView* view) {
    ClearComposition();
    if ([(id<NSTextInputClient>)view hasMarkedText]) {
        s_UnmarkText(view, @selector(unmarkText));
        [[view inputContext] discardMarkedText];
    }
}

void ClearInput() {
    NSWindow* window = [NSApp windowWithWindowNumber:s_Input.windowNumber];
    s_Input = {};
    CancelComposition([window contentView]);
}

void SetMarkedText(NSView* view, SEL selector, id string, NSRange selected, NSRange replacement) {
    s_SetMarkedText(view, selector, string, selected, replacement);
    if (!IsInputView(view))
        return;

    NSString* text = [string isKindOfClass:[NSAttributedString class]] ? [string string] : (NSString*)string;
    const NSUInteger length = [text length];
    if (length == 0) {
        ClearComposition();
        return;
    }

    const char* utf8 = [text UTF8String];
    s_Input.composition.text = utf8 ? utf8 : "";
    const NSUInteger selectionStart = selected.location == NSNotFound ? length : std::min(selected.location, length);
    NSUInteger caret = selectionStart;
    if (caret < length && CFStringIsSurrogateLowCharacter([text characterAtIndex:caret]) && caret > 0)
        --caret;
    s_Input.composition.caretByteOffset = [[text substringToIndex:caret] lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    s_Input.markedRange = NSMakeRange(0, length);
    s_Input.selectedRange = NSMakeRange(selectionStart, std::min(selected.length, length - selectionStart));
}

void UnmarkText(NSView* view, SEL selector) {
    s_UnmarkText(view, selector);
    if (IsInputView(view))
        ClearComposition();
}

void InsertText(NSView* view, SEL selector, id string, NSRange replacement) {
    if ([(id<NSTextInputClient>)view hasMarkedText])
        UnmarkText(view, @selector(unmarkText));
    s_InsertText(view, selector, string, replacement);
}

void KeyDown(NSView* view, SEL selector, NSEvent* event) {
    if (IsInputView(view) && [(id<NSTextInputClient>)view hasMarkedText]) {
        if (!([event modifierFlags] & NSEventModifierFlagCommand)) {
            // Return and editing keys belong to Cocoa while a conversion is active.
            [view interpretKeyEvents:@[event]];
            return;
        }
        CancelComposition(view);
    }
    s_KeyDown(view, selector, event);
}

void MouseDown(NSView* view, SEL selector, NSEvent* event) {
    if (IsInputView(view))
        CancelComposition(view);
    s_MouseDown(view, selector, event);
}

NSRange MarkedRange(NSView* view, SEL selector) {
    if (IsInputView(view))
        return s_Input.markedRange;
    return s_MarkedRange(view, selector);
}

NSRange SelectedRange(NSView* view, SEL selector) {
    if (IsInputView(view))
        return s_Input.selectedRange;
    return s_SelectedRange(view, selector);
}

NSRect FirstRect(NSView* view, SEL selector, NSRange range, NSRangePointer actual) {
    if (!IsInputView(view))
        return s_FirstRect(view, selector, range, actual);
    if (actual)
        *actual = range;
    return [[view window] convertRectToScreen:s_Input.rectInWindow];
}

template <typename Callback>
void HookMethod(Class view, SEL selector, Callback replacement, Callback& original) {
    Method method = class_getInstanceMethod(view, selector);
    original = reinterpret_cast<Callback>(method_setImplementation(method, reinterpret_cast<IMP>(replacement)));
}

} // namespace

void InstallImeSupport() {
    if (s_ImeInstalled)
        return;
    // The pinned GLFW Cocoa view implements NSTextInputClient, but GLFW only
    // exposes the characters sent by insertText: to its clients.
    Class view = NSClassFromString(@"GLFWContentView");
    if (!view)
        return;

    HookMethod(view, @selector(setMarkedText:selectedRange:replacementRange:), SetMarkedText, s_SetMarkedText);
    HookMethod(view, @selector(unmarkText), UnmarkText, s_UnmarkText);
    HookMethod(view, @selector(insertText:replacementRange:), InsertText, s_InsertText);
    HookMethod(view, @selector(keyDown:), KeyDown, s_KeyDown);
    HookMethod(view, @selector(mouseDown:), MouseDown, s_MouseDown);
    HookMethod(view, @selector(markedRange), MarkedRange, s_MarkedRange);
    HookMethod(view, @selector(selectedRange), SelectedRange, s_SelectedRange);
    HookMethod(view, @selector(firstRectForCharacterRange:actualRange:), FirstRect, s_FirstRect);

    [[NSNotificationCenter defaultCenter] addObserverForName:NSWindowDidResignKeyNotification
                                                      object:nil
                                                       queue:nil
                                                  usingBlock:^(NSNotification* notification) {
        NSWindow* window = [notification object];
        if (s_Input.id != 0 && [window windowNumber] == s_Input.windowNumber)
            ClearInput();
    }];
    s_ImeInstalled = true;
}

const ImeComposition* GetImeComposition(void* nativeWindow, unsigned int inputId) {
    NSWindow* window = (NSWindow*)nativeWindow;
    if (s_Input.id != inputId || !IsInputView([window contentView]) || s_Input.composition.text.empty())
        return nullptr;
    return &s_Input.composition;
}

void SetImeInput(void* nativeWindow, unsigned int inputId, float x, float y, float lineHeight) {
    NSWindow* window = (NSWindow*)nativeWindow;
    if (!s_ImeInstalled || ![window isKeyWindow])
        return;

    NSView* view = [window contentView];
    const bool changedInput = s_Input.id != inputId || s_Input.windowNumber != [window windowNumber];
    if (changedInput) {
        if (s_Input.id != 0)
            ClearInput();
        CancelComposition(view);
        s_Input.id = inputId;
        s_Input.windowNumber = [window windowNumber];
    }
    s_Input.drawnThisFrame = true;

    // ImGui supplies content coordinates in points with a top-left origin.
    // Convert through the Cocoa view so detached viewports work on any display.
    const NSRect bounds = [view bounds];
    const CGFloat caretY = [view isFlipped] ? NSMinY(bounds) + y : NSMaxY(bounds) - y - lineHeight;
    const NSRect rect = [view convertRect:NSMakeRect(NSMinX(bounds) + x, caretY, 1.0, lineHeight) toView:nil];
    if (changedInput || !NSEqualRects(s_Input.rectInWindow, rect)) {
        s_Input.rectInWindow = rect;
        [[view inputContext] invalidateCharacterCoordinates];
    }
}

void FinishImeFrame(unsigned int activeInputId) {
    if (s_Input.id != 0 && (s_Input.id != activeInputId || !s_Input.drawnThisFrame))
        ClearInput();
    s_Input.drawnThisFrame = false;
}

} // namespace MipsyncEngine::MacPlatform
