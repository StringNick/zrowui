// The keyboard. UIKit wants its answers at once, so the text of the focused field is kept here too: what the keyboard does changes this copy, goes to
// the app as ZH_EV_FIELD with a number, and the copy the app sends back counts only when the app has seen the last number.
#include "zh_ios.h"

@interface ZhPosition : UITextPosition
@property (nonatomic) NSUInteger at;
@end
@implementation ZhPosition
+ (instancetype)at:(NSUInteger)at { ZhPosition *p = [self new]; p.at = at; return p; }
- (NSString *)description { return [NSString stringWithFormat:@"%lu", (unsigned long)self.at]; }
@end

@interface ZhRange : UITextRange
@property (nonatomic) NSRange r;
@end
@implementation ZhRange
+ (instancetype)of:(NSRange)r { ZhRange *t = [self new]; t.r = r; return t; }
- (UITextPosition *)start { return [ZhPosition at:self.r.location]; }
- (UITextPosition *)end { return [ZhPosition at:NSMaxRange(self.r)]; }
- (BOOL)isEmpty { return self.r.length == 0; }
@end

static NSUInteger at_of(UITextPosition *p) { return ((ZhPosition *)p).at; }

@interface ZhTextInput ()
@property (nonatomic) NSMutableString *shown;
@property (nonatomic) NSRange sel, marked;     // `marked.location` is NSNotFound when nothing is
@property (nonatomic) uint32_t sent;
@property (nonatomic) uint32_t gone;           // the number under which the app was told that the person put the keyboard away
@property (nonatomic) BOOL on, multiline, going;
@property (nonatomic) CGRect caret;
@property (nonatomic) UITextInputStringTokenizer *words;
@property (nonatomic) CGPoint floating;
@end

@implementation ZhTextInput
@synthesize inputDelegate, markedTextStyle, keyboardType, returnKeyType, autocorrectionType, autocapitalizationType, spellCheckingType, smartQuotesType, smartDashesType,
    smartInsertDeleteType;
@synthesize secureTextEntry;

- (instancetype)initWithFrame:(CGRect)frame {
    if (!(self = [super initWithFrame:frame])) return nil;
    self.shown = [NSMutableString new];
    self.marked = NSMakeRange(NSNotFound, 0);
    self.words = [[UITextInputStringTokenizer alloc] initWithTextInput:self];
    self.isAccessibilityElement = NO;
    self.accessibilityElementsHidden = YES;
    return self;
}

- (BOOL)canBecomeFirstResponder { return self.on; }

- (void)takeEditor:(const zh_editor *)e {
    static const UIKeyboardType keys[] = { UIKeyboardTypeDefault, UIKeyboardTypeURL, UIKeyboardTypeEmailAddress, UIKeyboardTypeNumberPad, UIKeyboardTypePhonePad, UIKeyboardTypeDecimalPad };
    static const UIReturnKeyType enters[] = { UIReturnKeyDefault, UIReturnKeySend, UIReturnKeySearch, UIReturnKeyGo, UIReturnKeyDone, UIReturnKeyNext };
    if (!e->active) { [self letGo]; return; }
    // Said before the app heard of that: taken for a new focus, it would bring the keyboard up again.
    if (!self.on && e->seen < self.gone) return;
    CGRect caret = CGRectMake(e->caret[0], e->caret[1], e->caret[2], e->caret[3]);
    self.caret = caret;
    BOOL literal = (e->traits & ZH_TRAIT_LITERAL) != 0 || (e->traits & ZH_TRAIT_SECURE) != 0;
    UIKeyboardType k = keys[e->kind < 6u ? e->kind : 0u];
    UIReturnKeyType enter = enters[e->enter < 6u ? e->enter : 0u];
    UITextAutocorrectionType fixes = literal ? UITextAutocorrectionTypeNo : UITextAutocorrectionTypeDefault;
    BOOL secret = (e->traits & ZH_TRAIT_SECURE) != 0;
    BOOL other = k != self.keyboardType || enter != self.returnKeyType || fixes != self.autocorrectionType || secret != self.secureTextEntry;
    self.keyboardType = k;
    self.returnKeyType = enter;
    self.secureTextEntry = secret;
    self.autocorrectionType = fixes;
    self.spellCheckingType = literal ? UITextSpellCheckingTypeNo : UITextSpellCheckingTypeDefault;
    self.autocapitalizationType = literal ? UITextAutocapitalizationTypeNone : UITextAutocapitalizationTypeSentences;
    self.smartQuotesType = literal ? UITextSmartQuotesTypeNo : UITextSmartQuotesTypeDefault;
    self.smartDashesType = literal ? UITextSmartDashesTypeNo : UITextSmartDashesTypeDefault;
    self.smartInsertDeleteType = literal ? UITextSmartInsertDeleteTypeNo : UITextSmartInsertDeleteTypeDefault;
    self.multiline = (e->traits & ZH_TRAIT_MULTILINE) != 0;
    if (e->seen == self.sent || !self.on) {
        NSString *text = [[NSString alloc] initWithBytes:e->text length:e->text_len encoding:NSUTF8StringEncoding] ?: @"";
        NSUInteger from = MIN(e->sel_from, text.length), to = MIN(MAX(e->sel_to, e->sel_from), text.length);
        NSRange sel = NSMakeRange(from, to - from);
        if (![text isEqualToString:self.shown]) {
            [self.inputDelegate textWillChange:self];
            [self.shown setString:text];
            self.marked = NSMakeRange(NSNotFound, 0);
            self.sel = sel;
            [self.inputDelegate textDidChange:self];
        } else if (!NSEqualRanges(sel, self.sel)) {
            [self.inputDelegate selectionWillChange:self];
            self.sel = sel;
            [self.inputDelegate selectionDidChange:self];
        }
    }
    self.on = YES;
    if (!self.isFirstResponder) [self becomeFirstResponder];
    else if (other) [self reloadInputViews];
}

- (void)letGo {
    if (!self.on) return;
    self.on = NO;
    self.going = YES;
    self.marked = NSMakeRange(NSNotFound, 0);
    if (self.isFirstResponder) [self resignFirstResponder];
    [self.superview becomeFirstResponder];
    self.going = NO;
}

// The person put the keyboard away: the field has the focus no more.
- (BOOL)resignFirstResponder {
    BOOL ok = [super resignFirstResponder];
    if (ok && self.on && !self.going) {
        self.on = NO;
        [self say:NSMakeRange(0, 0) sel:self.sel text:@"" as:ZH_FIELD_HIDDEN];
        self.gone = self.sent;
    }
    return ok;
}

- (void)say:(NSRange)was sel:(NSRange)sel text:(NSString *)text as:(uint32_t)what {
    uint32_t u[6] = { (uint32_t)was.location, (uint32_t)NSMaxRange(was), (uint32_t)sel.location, (uint32_t)NSMaxRange(sel), ++_sent, what };
    NSData *d = [text dataUsingEncoding:NSUTF8StringEncoding];
    zh_push(ZH_FIRST, ZH_EV_FIELD, u, 6, NULL, 0, 0, d.bytes, d.length);
}

- (void)key:(NSString *)name {
    NSData *d = [name dataUsingEncoding:NSUTF8StringEncoding];
    for (uint32_t down = 2; down-- > 0;) zh_push(ZH_FIRST, ZH_EV_KEY, (uint32_t[]){ down, 0, 0 }, 3, NULL, 0, 0, d.bytes, d.length);
}

- (NSRange)inside:(NSRange)r {
    NSUInteger n = self.shown.length, from = MIN(r.location, n);
    return NSMakeRange(from, MIN(r.length, n - from));
}

- (void)put:(NSString *)text over:(NSRange)r {
    r = [self inside:r];
    [self.shown replaceCharactersInRange:r withString:text];
    self.sel = NSMakeRange(r.location + text.length, 0);
    self.marked = NSMakeRange(NSNotFound, 0);
    [self say:r sel:self.sel text:text as:ZH_FIELD_PLAIN];
}

- (NSRange)target { return self.marked.location != NSNotFound ? self.marked : self.sel; }

// ---- UIKeyInput ----

- (BOOL)hasText { return self.shown.length > 0; }

- (void)insertText:(NSString *)text {
    // What Enter does is for the field to say: a new line, or `on_submit`.
    if ([text isEqualToString:@"\n"]) { [self unmarkText]; [self key:@"Enter"]; return; }
    if ([text isEqualToString:@"\t"]) { [self key:@"Tab"]; return; }
    [self put:text over:self.target];
}

- (void)deleteBackward {
    NSRange r = self.target;
    if (r.length == 0) {
        if (r.location == 0) { [self key:@"Backspace"]; return; }
        r = [self.shown rangeOfComposedCharacterSequenceAtIndex:r.location - 1];
    }
    [self put:@"" over:r];
}

// ---- Marked text ----

- (UITextRange *)markedTextRange { return self.marked.location == NSNotFound ? nil : [ZhRange of:self.marked]; }

- (void)setMarkedText:(NSString *)text selectedRange:(NSRange)sel {
    NSRange r = [self inside:self.target];
    text = text ?: @"";
    [self.shown replaceCharactersInRange:r withString:text];
    self.marked = text.length ? NSMakeRange(r.location, text.length) : NSMakeRange(NSNotFound, 0);
    self.sel = NSMakeRange(r.location + MIN(sel.location, text.length), MIN(sel.length, text.length - MIN(sel.location, text.length)));
    [self say:r sel:self.sel text:text as:ZH_FIELD_MARKED];
}

- (void)unmarkText {
    if (self.marked.location == NSNotFound) return;
    self.marked = NSMakeRange(NSNotFound, 0);
    [self say:NSMakeRange(0, 0) sel:self.sel text:@"" as:ZH_FIELD_LEFT];
}

// ---- Text and selection ----

- (NSString *)textInRange:(UITextRange *)range { return [self.shown substringWithRange:[self inside:((ZhRange *)range).r]]; }
- (void)replaceRange:(UITextRange *)range withText:(NSString *)text { [self put:text over:((ZhRange *)range).r]; }
- (UITextRange *)selectedTextRange { return [ZhRange of:[self inside:self.sel]]; }

- (void)setSelectedTextRange:(UITextRange *)range {
    NSRange r = range ? [self inside:((ZhRange *)range).r] : NSMakeRange(self.shown.length, 0);
    if (NSEqualRanges(r, self.sel)) return;
    self.sel = r;
    [self say:NSMakeRange(r.location, 0) sel:r text:@"" as:ZH_FIELD_PLAIN];
}

- (UITextPosition *)beginningOfDocument { return [ZhPosition at:0]; }
- (UITextPosition *)endOfDocument { return [ZhPosition at:self.shown.length]; }
- (UITextRange *)textRangeFromPosition:(UITextPosition *)a toPosition:(UITextPosition *)b {
    NSUInteger x = MIN(at_of(a), at_of(b)), y = MAX(at_of(a), at_of(b));
    return [ZhRange of:NSMakeRange(x, y - x)];
}
- (UITextPosition *)positionFromPosition:(UITextPosition *)p offset:(NSInteger)by {
    NSInteger to = (NSInteger)at_of(p) + by;
    return to < 0 || (NSUInteger)to > self.shown.length ? nil : [ZhPosition at:(NSUInteger)to];
}
- (UITextPosition *)positionFromPosition:(UITextPosition *)p inDirection:(UITextLayoutDirection)way offset:(NSInteger)by {
    return [self positionFromPosition:p offset:way == UITextLayoutDirectionLeft || way == UITextLayoutDirectionUp ? -by : by];
}
- (NSComparisonResult)comparePosition:(UITextPosition *)a toPosition:(UITextPosition *)b { return [@(at_of(a)) compare:@(at_of(b))]; }
- (NSInteger)offsetFromPosition:(UITextPosition *)a toPosition:(UITextPosition *)b { return (NSInteger)at_of(b) - (NSInteger)at_of(a); }
- (id<UITextInputTokenizer>)tokenizer { return self.words; }
- (UITextPosition *)positionWithinRange:(UITextRange *)range farthestInDirection:(UITextLayoutDirection)way {
    return way == UITextLayoutDirectionLeft || way == UITextLayoutDirectionUp ? range.start : range.end;
}
- (UITextRange *)characterRangeByExtendingPosition:(UITextPosition *)p inDirection:(UITextLayoutDirection)way {
    BOOL back = way == UITextLayoutDirectionLeft || way == UITextLayoutDirectionUp;
    return back ? [ZhRange of:NSMakeRange(0, at_of(p))] : [ZhRange of:NSMakeRange(at_of(p), self.shown.length - at_of(p))];
}
- (NSWritingDirection)baseWritingDirectionForPosition:(UITextPosition *)p inDirection:(UITextStorageDirection)way { (void)p; (void)way; return NSWritingDirectionNatural; }
- (void)setBaseWritingDirection:(NSWritingDirection)way forRange:(UITextRange *)range { (void)way; (void)range; }

// ---- Places. The app draws the text and selects in it by touch; the system only needs to know where the caret is ----

- (CGRect)firstRectForRange:(UITextRange *)range { (void)range; return self.caret; }
- (CGRect)caretRectForPosition:(UITextPosition *)p { (void)p; return self.caret; }
- (NSArray<UITextSelectionRect *> *)selectionRectsForRange:(UITextRange *)range { (void)range; return @[]; }
- (UITextPosition *)closestPositionToPoint:(CGPoint)at { (void)at; return [ZhPosition at:NSMaxRange([self inside:self.sel])]; }
- (UITextPosition *)closestPositionToPoint:(CGPoint)at withinRange:(UITextRange *)range { (void)range; return [self closestPositionToPoint:at]; }
- (UITextRange *)characterRangeAtPoint:(CGPoint)at { (void)at; return nil; }

// A finger that rests on the space bar moves the caret.
- (void)beginFloatingCursorAtPoint:(CGPoint)at { self.floating = at; }
- (void)updateFloatingCursorAtPoint:(CGPoint)at {
    const CGFloat across = 9, down = 22;
    while (fabs(at.x - self.floating.x) >= across) {
        BOOL on = at.x > self.floating.x;
        [self key:on ? @"ArrowRight" : @"ArrowLeft"];
        self.floating = CGPointMake(self.floating.x + (on ? across : -across), self.floating.y);
    }
    while (fabs(at.y - self.floating.y) >= down) {
        BOOL on = at.y > self.floating.y;
        [self key:on ? @"ArrowDown" : @"ArrowUp"];
        self.floating = CGPointMake(self.floating.x, self.floating.y + (on ? down : -down));
    }
}
- (void)endFloatingCursor {}

// ---- Keys of a keyboard on a desk ----

- (void)pressesBegan:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event { if (!zh_ios_keys(presses, YES, YES)) [super pressesBegan:presses withEvent:event]; }
- (void)pressesEnded:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event { if (!zh_ios_keys(presses, NO, YES)) [super pressesEnded:presses withEvent:event]; }

// ---- Commands of the edit menu ----

- (BOOL)canPerformAction:(SEL)action withSender:(id)sender {
    int may = zh_ios_may_edit(action);
    (void)sender;
    return may > 0;
}
- (void)cut:(id)sender { (void)sender; zh_ios_edited(@"cut"); }
- (void)copy:(id)sender { (void)sender; zh_ios_edited(@"copy"); }
- (void)paste:(id)sender { (void)sender; zh_ios_edited(@"paste"); }
- (void)selectAll:(id)sender { (void)sender; zh_ios_edited(@"select-all"); }

@end
