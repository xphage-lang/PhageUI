// view.inc -- FusionMacView: the AppKit view (included by
// shell.mm.inc; not a standalone TU).
//
// Layer-backed by a CAMetalLayer in Vulkan mode (MoltenVK
// presents into it through VK_EXT_metal_surface); a plain
// drawRect view in the labelled software-oracle fallback.
// Input mapping mirrors the Linux shell: mouse into the
// engine pointer pulses, wheel into fusion_scroll_at /
// fusion_scroll_by, keys into FUSION_KEY_* / ASCII / control
// codes (Tab/Shift-Tab, arrows with Shift/Ctrl/Option/Cmd
// variants, Home/End/PageUp/PageDown, Ctrl-letter and
// Cmd-letter chords -- Cmd is the macOS spelling of the
// engine's Ctrl chords for copy/cut/paste/select-all/undo).
// Text input goes through NSTextInputClient: marked text is
// the engine IME preedit (fusion_ime_begin/update), commit
// is fusion_ime_commit, so Bengali/CJK/emoji composition
// works in the focused field exactly as on Android.

@interface FusionMacView : NSView <NSTextInputClient> {
  @public
    fusion_mac::Shell *_shell;
    BOOL _useMetalLayer;
    BOOL _needsRecreate; // swapchain size stale (resize/backing)
    NSString *_markedText;
    NSRange _markedSelection; // selection inside marked text
    double _scrollAccum;      // fractional wheel remainder
    NSTrackingArea *_tracking;
}
- (instancetype)initWithFrame:(NSRect)frame
                        shell:(fusion_mac::Shell *)shell
                useMetalLayer:(BOOL)useMetal;
- (CAMetalLayer *)metalLayer;
- (void)syncGeometry;
- (void)switchToFallbackDrawing;
@end

@implementation FusionMacView

- (instancetype)initWithFrame:(NSRect)frame
                        shell:(fusion_mac::Shell *)shell
                useMetalLayer:(BOOL)useMetal {
    self = [super initWithFrame:frame];
    if (self) {
        _shell = shell;
        _useMetalLayer = useMetal;
        _markedText = @"";
        _markedSelection = NSMakeRange(0, 0);
        self.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        if (useMetal) self.wantsLayer = YES;
    }
    return self;
}

- (CALayer *)makeBackingLayer {
    if (_useMetalLayer) return [CAMetalLayer layer];
    return [super makeBackingLayer];
}

- (CAMetalLayer *)metalLayer {
    return _useMetalLayer ? (CAMetalLayer *)self.layer : nil;
}

- (BOOL)isFlipped { return NO; } // AppKit bottom-left; shell converts
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)canBecomeKeyView { return YES; }

// Push current points/backing geometry into the shell and
// the metal layer; a changed device-pixel size marks the
// swapchain for recreate before the next present.
- (void)syncGeometry {
    NSSize size = self.bounds.size;
    double backing = self.window ? self.window.backingScaleFactor : 1.0;
    if (backing <= 0) backing = 1.0;
    bool changed = size.width != _shell->win_w_pt ||
                   size.height != _shell->win_h_pt ||
                   backing != _shell->backing;
    _shell->win_w_pt = size.width;
    _shell->win_h_pt = size.height;
    _shell->backing = backing;
    CAMetalLayer *layer = [self metalLayer];
    if (layer) {
        layer.contentsScale = backing;
        CGSize drawable = CGSizeMake(size.width * backing,
                                     size.height * backing);
        if (!CGSizeEqualToSize(layer.drawableSize, drawable)) {
            layer.drawableSize = drawable;
            changed = true;
        }
    }
    if (changed && !_shell->fallback) _needsRecreate = YES;
    if (_shell->fallback) [self setNeedsDisplay:YES];
}

- (void)setFrameSize:(NSSize)newSize {
    [super setFrameSize:newSize];
    [self syncGeometry];
}

- (void)viewDidChangeBackingProperties {
    [super viewDidChangeBackingProperties];
    [self syncGeometry];
}

- (void)viewDidMoveToWindow {
    [super viewDidMoveToWindow];
    [self syncGeometry];
    if (self.window) [self.window makeFirstResponder:self];
}

// Vulkan failed after the window existed: drop the metal
// layer and draw the software oracle in drawRect instead.
// The caller tears the renderer down first (the surface
// references this layer) and labels the mode in the log.
- (void)switchToFallbackDrawing {
    _useMetalLayer = NO;
    self.wantsLayer = NO;
    self.layer = nil;
    [self setNeedsDisplay:YES];
}

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_tracking) [self removeTrackingArea:_tracking];
    _tracking = [[NSTrackingArea alloc]
        initWithRect:self.bounds
             options:NSTrackingMouseMoved | NSTrackingActiveInKeyWindow |
                     NSTrackingInVisibleRect
               owner:self
            userInfo:nil];
    [self addTrackingArea:_tracking];
}

// ---- pointer ------------------------------------------------

- (void)logicalForEvent:(NSEvent *)event
                      x:(long long *)lx
                      y:(long long *)ly {
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    _shell->logical_from_point(p.x, p.y, lx, ly);
}

- (void)mouseMoved:(NSEvent *)event {
    long long lx, ly;
    [self logicalForEvent:event x:&lx y:&ly];
    fusion_pointer_move(_shell->engine, lx, ly);
    Fusion &e = _shell->engine;
    if (e.hover >= 0 && e.hover < (long long)e.kind.size() &&
        e.kind[(size_t)e.hover] == FUSION_TEXT_FIELD)
        [[NSCursor IBeamCursor] set];
    else
        [[NSCursor arrowCursor] set];
}

- (void)mouseDown:(NSEvent *)event {
    [self.window makeFirstResponder:self];
    long long lx, ly;
    [self logicalForEvent:event x:&lx y:&ly];
    fusion_pointer_move(_shell->engine, lx, ly);
    fusion_pointer_down(_shell->engine, lx, ly);
    fusion_mac::drain_events(_shell);
    fusion_mac::drain_hooks(_shell);
}

- (void)mouseDragged:(NSEvent *)event {
    long long lx, ly;
    [self logicalForEvent:event x:&lx y:&ly];
    fusion_pointer_move(_shell->engine, lx, ly);
}

- (void)mouseUp:(NSEvent *)event {
    long long lx, ly;
    [self logicalForEvent:event x:&lx y:&ly];
    fusion_pointer_up(_shell->engine, lx, ly);
    fusion_mac::drain_events(_shell);
    fusion_mac::drain_hooks(_shell);
}

- (void)scrollWheel:(NSEvent *)event {
    long long lx, ly;
    [self logicalForEvent:event x:&lx y:&ly];
    double delta = event.scrollingDeltaY;
    if (delta == 0) delta = event.scrollingDeltaX;
    if (delta == 0) return;
    // AppKit deltaY > 0 scrolls up; engine dy > 0 scrolls
    // the content down (Linux wheel-down = +48). Precise
    // (trackpad) deltas are points; line deltas are notches.
    double dy = event.hasPreciseScrollingDeltas
                    ? -delta / _shell->fit_scale_pt()
                    : -delta * 48.0;
    _scrollAccum += dy;
    long long whole = (long long)_scrollAccum;
    if (whole == 0) return;
    _scrollAccum -= (double)whole;
    long long id = fusion_scroll_at(_shell->engine, lx, ly);
    if (id >= 0) fusion_scroll_by(_shell->engine, id, whole);
}

// ---- keyboard -----------------------------------------------

- (void)sendKey:(long long)code {
    if (code == 22) // Ctrl+V: sync pasteboard first (contract)
        fusion_mac::clipboard_sync_from_pasteboard(_shell);
    fusion_key(_shell->engine, code);
    fusion_mac::drain_events(_shell);
    fusion_mac::drain_hooks(_shell);
}

- (void)keyDown:(NSEvent *)event {
    // While composing, the input method owns the keys.
    if ([self hasMarkedText]) {
        [self interpretKeyEvents:@[ event ]];
        return;
    }
    NSEventModifierFlags mods = event.modifierFlags;
    BOOL shift = (mods & NSEventModifierFlagShift) != 0;
    BOOL ctrl = (mods & NSEventModifierFlagControl) != 0;
    BOOL option = (mods & NSEventModifierFlagOption) != 0;
    BOOL cmd = (mods & NSEventModifierFlagCommand) != 0;
    NSString *chars = event.charactersIgnoringModifiers;
    unichar c = chars.length ? [chars characterAtIndex:0] : 0;

    // Function / navigation keys (NSFunctionKey range).
    switch (c) {
        case NSUpArrowFunctionKey:
            [self sendKey:cmd ? FUSION_KEY_CTRL_HOME
                              : shift ? FUSION_KEY_SHIFT_UP
                                      : FUSION_KEY_UP];
            return;
        case NSDownArrowFunctionKey:
            [self sendKey:cmd ? FUSION_KEY_CTRL_END
                              : shift ? FUSION_KEY_SHIFT_DOWN
                                      : FUSION_KEY_DOWN];
            return;
        case NSLeftArrowFunctionKey:
            [self sendKey:cmd ? (shift ? FUSION_KEY_SHIFT_HOME
                                       : FUSION_KEY_HOME)
                          : (ctrl || option) ? FUSION_KEY_CTRL_LEFT
                          : shift ? FUSION_KEY_SHIFT_LEFT
                                  : FUSION_KEY_LEFT];
            return;
        case NSRightArrowFunctionKey:
            [self sendKey:cmd ? (shift ? FUSION_KEY_SHIFT_END
                                       : FUSION_KEY_END)
                          : (ctrl || option) ? FUSION_KEY_CTRL_RIGHT
                          : shift ? FUSION_KEY_SHIFT_RIGHT
                                  : FUSION_KEY_RIGHT];
            return;
        case NSHomeFunctionKey:
            [self sendKey:ctrl ? FUSION_KEY_CTRL_HOME
                          : shift ? FUSION_KEY_SHIFT_HOME
                                  : FUSION_KEY_HOME];
            return;
        case NSEndFunctionKey:
            [self sendKey:ctrl ? FUSION_KEY_CTRL_END
                          : shift ? FUSION_KEY_SHIFT_END
                                  : FUSION_KEY_END];
            return;
        case NSPageUpFunctionKey:
            [self sendKey:FUSION_KEY_PAGE_UP];
            return;
        case NSPageDownFunctionKey:
            [self sendKey:FUSION_KEY_PAGE_DOWN];
            return;
        case NSDeleteFunctionKey: // forward delete
            [self sendKey:(ctrl || option) ? FUSION_KEY_CTRL_DELETE
                                           : FUSION_KEY_DELETE];
            return;
        default:
            break;
    }
    if (c == 0x7F) { // Backspace
        [self sendKey:(ctrl || option) ? FUSION_KEY_CTRL_BACKSPACE
                                       : FUSION_KEY_BACKSPACE];
        return;
    }
    if (c == '\t') {
        [self sendKey:shift ? FUSION_KEY_SHIFT_TAB : FUSION_KEY_TAB];
        return;
    }
    if (c == '\r' || c == '\n' || c == 0x03) { // Return / keypad enter
        [self sendKey:FUSION_KEY_ENTER];
        return;
    }
    if (c == 0x1B) { // Escape goes to the engine (overlay dismiss)
        [self sendKey:FUSION_KEY_ESCAPE];
        return;
    }
    // Cmd chords: the macOS spelling of the engine Ctrl
    // chords. Cmd+Q / Cmd+W keep their platform meaning.
    // (Shift+Cmd+Z reports 'Z', so match case-insensitively.)
    unichar lower = (c >= 'A' && c <= 'Z') ? (unichar)(c - 'A' + 'a') : c;
    if (cmd && lower >= 'a' && lower <= 'z') {
        c = lower;
        if (c == 'q') {
            [NSApp terminate:nil];
            return;
        }
        if (c == 'w') {
            [self.window performClose:nil];
            return;
        }
        switch (c) {
            case 'a': case 'c': case 'x': case 'v':
            case 's': case 'f': case 'p':
                [self sendKey:(long long)(c - 'a' + 1)];
                return;
            case 'z':
                [self sendKey:shift ? FUSION_KEY_CTRL_Y
                                    : FUSION_KEY_CTRL_Z];
                return;
            default:
                break;
        }
        [super keyDown:event]; // unhandled Cmd chord: menu/beep path
        return;
    }
    // Ctrl-letter chords (Linux mapping): control codes.
    if (ctrl && lower >= 'a' && lower <= 'z') {
        [self sendKey:(long long)(lower - 'a' + 1)];
        return;
    }
    // Everything else is text input: plain typing, dead
    // keys and IME composition arrive via NSTextInputClient.
    [self interpretKeyEvents:@[ event ]];
}

- (void)doCommandBySelector:(SEL)selector {
    NSString *name = NSStringFromSelector(selector);
    static NSDictionary<NSString *, NSNumber *> *map = nil;
    if (!map) {
        map = @{
            @"insertNewline:" : @(FUSION_KEY_ENTER),
            @"insertTab:" : @(FUSION_KEY_TAB),
            @"insertBacktab:" : @(FUSION_KEY_SHIFT_TAB),
            @"deleteBackward:" : @(FUSION_KEY_BACKSPACE),
            @"deleteForward:" : @(FUSION_KEY_DELETE),
            @"deleteWordBackward:" : @(FUSION_KEY_CTRL_BACKSPACE),
            @"deleteWordForward:" : @(FUSION_KEY_CTRL_DELETE),
            @"moveLeft:" : @(FUSION_KEY_LEFT),
            @"moveRight:" : @(FUSION_KEY_RIGHT),
            @"moveUp:" : @(FUSION_KEY_UP),
            @"moveDown:" : @(FUSION_KEY_DOWN),
            @"moveWordLeft:" : @(FUSION_KEY_CTRL_LEFT),
            @"moveWordRight:" : @(FUSION_KEY_CTRL_RIGHT),
            @"moveToBeginningOfLine:" : @(FUSION_KEY_HOME),
            @"moveToEndOfLine:" : @(FUSION_KEY_END),
            @"moveToBeginningOfDocument:" : @(FUSION_KEY_CTRL_HOME),
            @"moveToEndOfDocument:" : @(FUSION_KEY_CTRL_END),
            @"pageUp:" : @(FUSION_KEY_PAGE_UP),
            @"pageDown:" : @(FUSION_KEY_PAGE_DOWN),
            @"cancelOperation:" : @(FUSION_KEY_ESCAPE),
            @"selectAll:" : @(FUSION_KEY_CTRL_A),
            @"copy:" : @(FUSION_KEY_CTRL_C),
            @"cut:" : @(FUSION_KEY_CTRL_X),
            @"paste:" : @(FUSION_KEY_CTRL_V),
            @"undo:" : @(FUSION_KEY_CTRL_Z),
            @"redo:" : @(FUSION_KEY_CTRL_Y),
        };
    }
    NSNumber *code = map[name];
    if (code) {
        if ([self hasMarkedText] &&
            [name isEqualToString:@"cancelOperation:"]) {
            fusion_ime_cancel(_shell->engine);
            _markedText = @"";
            _markedSelection = NSMakeRange(0, 0);
            return;
        }
        [self sendKey:code.longLongValue];
        return;
    }
    // Unhandled editing command: name it once, never beep-loop.
    static NSMutableSet<NSString *> *logged = nil;
    if (!logged) logged = [NSMutableSet set];
    if (![logged containsObject:name]) {
        [logged addObject:name];
        fusion_mac::log_str("editing command not wired: " +
                            std::string(name.UTF8String));
    }
}

// Edit-menu actions (also the Cmd-chord equivalents).
- (void)copy:(id)sender { (void)sender; [self sendKey:FUSION_KEY_CTRL_C]; }
- (void)cut:(id)sender { (void)sender; [self sendKey:FUSION_KEY_CTRL_X]; }
- (void)paste:(id)sender { (void)sender; [self sendKey:FUSION_KEY_CTRL_V]; }
- (void)selectAll:(id)sender {
    (void)sender;
    [self sendKey:FUSION_KEY_CTRL_A];
}

// ---- NSTextInputClient (IME) --------------------------------

- (NSString *)stringFromInput:(id)string {
    if ([string isKindOfClass:[NSAttributedString class]])
        return [(NSAttributedString *)string string];
    if ([string isKindOfClass:[NSString class]]) return string;
    return @"";
}

// Delete a UTF-16 range of the focused field around the
// caret (reconversion replacing committed text).
- (void)deleteFieldRange:(NSRange)range {
    std::string field = fusion_ime_text(_shell->engine);
    NSString *field_ns = [NSString stringWithUTF8String:field.c_str()];
    if (!field_ns) return;
    long long caret = fusion_ime_caret(_shell->engine);
    NSUInteger loc = range.location;
    NSUInteger end = loc + range.length;
    if (end > field_ns.length) end = field_ns.length;
    if (loc > end) loc = end;
    long long start_byte = (long long)[[field_ns
        substringToIndex:loc] lengthOfBytesUsingEncoding:
                                  NSUTF8StringEncoding];
    long long end_byte = (long long)[[field_ns
        substringToIndex:end] lengthOfBytesUsingEncoding:
                                  NSUTF8StringEncoding];
    long long before = caret > start_byte ? caret - start_byte : 0;
    long long after = end_byte > caret ? end_byte - caret : 0;
    if (before || after)
        fusion_ime_delete_surrounding(_shell->engine, before, after);
}

- (void)insertText:(id)string replacementRange:(NSRange)replacementRange {
    NSString *text = [self stringFromInput:string];
    BOOL wasComposing = [self hasMarkedText];
    _markedText = @"";
    _markedSelection = NSMakeRange(0, 0);
    if (text.length == 0) {
        if (wasComposing) fusion_ime_cancel(_shell->engine);
        return;
    }
    std::string utf8 = text.UTF8String ? text.UTF8String : "";
    if (wasComposing) {
        // Commit replaces the preedit at the caret.
        fusion_ime_commit(_shell->engine, utf8);
    } else if (replacementRange.location != NSNotFound &&
               replacementRange.length > 0) {
        // Reconversion / replacement of committed text:
        // delete the replaced span around the caret, then
        // commit. Ranges are UTF-16; the engine counts bytes.
        [self deleteFieldRange:replacementRange];
        fusion_ime_commit(_shell->engine, utf8);
    } else if (utf8.size() == 1 && utf8[0] >= 32 && utf8[0] < 127) {
        // Plain ASCII typing takes the engine key path
        // (shortcuts, activation, field insert alike).
        [self sendKey:(unsigned char)utf8[0]];
        return;
    } else {
        // Non-ASCII / multi-char commit (dictation, emoji
        // picker): insert at the caret in the focused field.
        if (!fusion_ime_commit(_shell->engine, utf8))
            fusion_mac::log_line(
                "text commit with no focused text field ignored");
    }
    fusion_mac::drain_events(_shell);
    fusion_mac::drain_hooks(_shell);
}

- (void)setMarkedText:(id)string
        selectedRange:(NSRange)selectedRange
     replacementRange:(NSRange)replacementRange {
    NSString *text = [self stringFromInput:string];
    if (text.length == 0) {
        [self unmarkText];
        return;
    }
    if (![self hasMarkedText]) {
        // Reconversion: composition replacing committed text
        // deletes that span first, so commit cannot duplicate.
        if (replacementRange.location != NSNotFound &&
            replacementRange.length > 0)
            [self deleteFieldRange:replacementRange];
        fusion_ime_begin(_shell->engine);
    }
    _markedText = [text copy];
    _markedSelection = selectedRange;
    fusion_ime_update(_shell->engine,
                      text.UTF8String ? text.UTF8String : "");
}

- (void)unmarkText {
    if (_markedText.length) {
        // Unmark commits the marked text as-is.
        fusion_ime_commit(_shell->engine,
                          _markedText.UTF8String
                              ? _markedText.UTF8String
                              : "");
        fusion_mac::drain_events(_shell);
        fusion_mac::drain_hooks(_shell);
    } else {
        fusion_ime_cancel(_shell->engine);
    }
    _markedText = @"";
    _markedSelection = NSMakeRange(0, 0);
}

- (BOOL)hasMarkedText { return _markedText.length > 0; }

// Caret as a UTF-16 offset into the focused field's text.
- (NSUInteger)caretUtf16 {
    std::string field = fusion_ime_text(_shell->engine);
    long long caret = fusion_ime_caret(_shell->engine);
    if (caret < 0) caret = 0;
    if (caret > (long long)field.size()) caret = (long long)field.size();
    NSString *prefix = [[NSString alloc]
        initWithBytes:field.data()
               length:(NSUInteger)caret
             encoding:NSUTF8StringEncoding];
    return prefix ? prefix.length : 0;
}

- (NSRange)selectedRange {
    NSUInteger caret = [self caretUtf16];
    if ([self hasMarkedText]) {
        NSUInteger loc = caret + _markedSelection.location;
        if (loc > caret + _markedText.length)
            loc = caret + _markedText.length;
        return NSMakeRange(loc, _markedSelection.length);
    }
    return NSMakeRange(caret, 0);
}

- (NSRange)markedRange {
    if (![self hasMarkedText]) return NSMakeRange(NSNotFound, 0);
    return NSMakeRange([self caretUtf16], _markedText.length);
}

- (NSAttributedString *)attributedSubstringForProposedRange:(NSRange)range
                                                actualRange:
                                                    (NSRangePointer)actual {
    std::string field = fusion_ime_text(_shell->engine);
    NSString *field_ns = [NSString stringWithUTF8String:field.c_str()];
    if (!field_ns) field_ns = @"";
    // The document the IME sees is field text with the
    // marked text spliced at the caret.
    NSUInteger caret = [self caretUtf16];
    NSString *doc = field_ns;
    if ([self hasMarkedText] && caret <= field_ns.length)
        doc = [NSString stringWithFormat:@"%@%@%@",
                       [field_ns substringToIndex:caret], _markedText,
                       [field_ns substringFromIndex:caret]];
    NSUInteger loc = range.location == NSNotFound ? 0 : range.location;
    if (loc > doc.length) loc = doc.length;
    NSUInteger len = range.length;
    if (loc + len > doc.length) len = doc.length - loc;
    if (actual) *actual = NSMakeRange(loc, len);
    return [[NSAttributedString alloc]
        initWithString:[doc substringWithRange:NSMakeRange(loc, len)]];
}

- (NSArray<NSAttributedStringKey> *)validAttributesForMarkedText {
    return @[];
}

// Screen rect of the focused field (candidate window anchor).
- (NSRect)firstRectForCharacterRange:(NSRange)range
                         actualRange:(NSRangePointer)actual {
    if (actual) *actual = range;
    Fusion &e = _shell->engine;
    NSRect view_rect = self.bounds;
    if (e.focus >= 0 && e.focus < (long long)e.x.size()) {
        double scale = _shell->fit_scale_pt();
        double fx = fusion_abs_x(e, e.focus) * scale;
        double fy_top =
            (fusion_abs_y(e, e.focus) + _shell->offset_y()) * scale;
        double fw = e.w[(size_t)e.focus] * scale;
        double fh = e.h[(size_t)e.focus] * scale;
        view_rect = NSMakeRect(fx, _shell->win_h_pt - fy_top - fh,
                               fw > 0 ? fw : 40, fh > 0 ? fh : 20);
    }
    NSRect window_rect = [self convertRect:view_rect toView:nil];
    return [self.window convertRectToScreen:window_rect];
}

- (NSUInteger)characterIndexForPoint:(NSPoint)point {
    (void)point;
    return [self selectedRange].location;
}

- (CGFloat)baselineDeltaForCharacterAtIndex:(NSUInteger)index {
    (void)index;
    return 4.0;
}

- (BOOL)resignFirstResponder {
    if ([self hasMarkedText]) {
        fusion_ime_cancel(_shell->engine);
        _markedText = @"";
        _markedSelection = NSMakeRange(0, 0);
    }
    return [super resignFirstResponder];
}

// ---- fallback drawing (software oracle blit) -----------------

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    if (!_shell->fallback) return; // Vulkan presents via the layer
    std::vector<unsigned char> rgba;
    fusion_mac::oracle_frame_rgba(_shell, &rgba);
    fusion_mac::drain_hooks(_shell);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGDataProviderRef provider = CGDataProviderCreateWithData(
        nullptr, rgba.data(), rgba.size(), nullptr);
    CGImageRef image = CGImageCreate(
        fusion_mac::kLogicalW, fusion_mac::kLogicalH, 8, 32,
        fusion_mac::kLogicalW * 4, cs,
        kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big,
        provider, nullptr, false, kCGRenderingIntentDefault);
    CGContextRef ctx = NSGraphicsContext.currentContext.CGContext;
    // Letterbox background, then the scene centred like the
    // Vulkan path (uniform fit scale, centred vertically).
    CGContextSetRGBFillColor(ctx, 0.05, 0.05, 0.10, 1.0);
    CGContextFillRect(ctx, NSRectToCGRect(self.bounds));
    double scale = _shell->fit_scale_pt();
    double w = fusion_mac::kLogicalW * scale;
    double h = fusion_mac::kLogicalH * scale;
    // Same mapping as the Vulkan path: left-aligned,
    // centred vertically (push-constant offset_y).
    CGRect dest = CGRectMake(0, (_shell->win_h_pt - h) / 2.0, w, h);
    CGContextSetInterpolationQuality(ctx, kCGInterpolationNone);
    if (image) CGContextDrawImage(ctx, dest, image);
    if (image) CGImageRelease(image);
    CGDataProviderRelease(provider);
    CGColorSpaceRelease(cs);
    _shell->presented++;
}

@end
