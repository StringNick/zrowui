// The bar with Cut, Copy and Paste. The app asks for it with what can be done now and hears which one was taken; it does the work itself.
#include "zh_ios.h"

@interface ZhEditMenu : NSObject <UIEditMenuInteractionDelegate>
@property (nonatomic) UIEditMenuInteraction *plain, *field;
@property (nonatomic, copy) zh_answer done;
@property (nonatomic) NSDictionary *can;
@end

static ZhEditMenu *g_menu;
// Read when the person took Paste, not later: only then does the system give it without a question.
static NSString *g_pasted;

static BOOL is_on(NSString *key) { return [g_menu.can[key] boolValue]; }

@implementation ZhEditMenu
- (void)take:(NSString *)name {
    zh_answer done = self.done;
    self.done = nil;
    if (done) done(ZH_ANSWER_OK, @{ @"Text" : @{ @"text" : name } });
}
- (UIMenu *)editMenuInteraction:(UIEditMenuInteraction *)bar menuForConfiguration:(UIEditMenuConfiguration *)c suggestedActions:(NSArray<UIMenuElement *> *)system {
    (void)bar; (void)c;
    // Over a field the system knows the commands, see `canPerformAction`. A text that is no field has only this one.
    if (zh_ios_input().isFirstResponder) return [UIMenu menuWithChildren:system];
    __weak ZhEditMenu *me = self;
    UIAction *copy = [UIAction actionWithTitle:NSLocalizedStringFromTableInBundle(@"Copy", nil, [NSBundle bundleForClass:UIApplication.class], nil) image:nil identifier:nil
                                       handler:^(UIAction *a) { (void)a; [me take:@"copy"]; }];
    return [UIMenu menuWithChildren:@[ copy ]];
}
- (CGRect)editMenuInteraction:(UIEditMenuInteraction *)bar targetRectForConfiguration:(UIEditMenuConfiguration *)c {
    (void)bar;
    NSDictionary *at = self.can[@"at"];
    return at ? zh_apple_rect(at) : (CGRect){ c.sourcePoint, CGSizeMake(1, 1) };
}
- (void)editMenuInteraction:(UIEditMenuInteraction *)bar willDismissMenuForConfiguration:(UIEditMenuConfiguration *)c animator:(id<UIEditMenuInteractionAnimating>)a {
    (void)bar; (void)c;
    // The command that was taken comes after this.
    [a addCompletion:^{ zh_answer done = self.done; self.done = nil; if (done) done(ZH_ANSWER_CANCELLED, nil); }];
}
@end

void zh_ios_edit_menu(NSDictionary *a, zh_answer done) {
    if (!g_menu) {
        g_menu = [ZhEditMenu new];
        g_menu.plain = [[UIEditMenuInteraction alloc] initWithDelegate:g_menu];
        [zh_ios_view() addInteraction:g_menu.plain];
        // Commands are looked for from the view of the bar on, so a field has one of its own.
        g_menu.field = [[UIEditMenuInteraction alloc] initWithDelegate:g_menu];
        [zh_ios_input() addInteraction:g_menu.field];
    }
    if (g_menu.done) { g_menu.done(ZH_ANSWER_CANCELLED, nil); g_menu.done = nil; }
    g_menu.can = a;
    g_menu.done = done;
    CGRect at = zh_apple_rect(a[@"at"]);
    [zh_ios_input().isFirstResponder ? g_menu.field : g_menu.plain presentEditMenuWithConfiguration:[UIEditMenuConfiguration configurationWithIdentifier:nil sourcePoint:CGPointMake(CGRectGetMidX(at), CGRectGetMinY(at))]];
}

// 1: may, 0: may not, -1: none of ours.
int zh_ios_may_edit(SEL action) {
    BOOL open = g_menu.done != nil;
    if (action == @selector(paste:)) return !open || is_on(@"paste");
    if (action == @selector(cut:)) return open && is_on(@"cut");
    if (action == @selector(copy:)) return open && is_on(@"copy");
    if (action == @selector(selectAll:) || action == @selector(select:)) return open && action == @selector(selectAll:) && is_on(@"select_all");
    return -1;
}

void zh_ios_edited(NSString *name) {
    if ([name isEqualToString:@"paste"]) g_pasted = UIPasteboard.generalPasteboard.string;
    if (g_menu.done) { [g_menu take:name]; return; }
    // Command+V of a keyboard on a desk came as a command. For the app it is the key again.
    if ([name isEqualToString:@"paste"]) zh_push(ZH_FIRST, ZH_EV_KEY, (uint32_t[]){ 1, ZH_MOD_META, 0 }, 3, NULL, 0, zh_now_ns(), "v", 1);
}

NSString *zh_ios_pasted(void) {
    NSString *s = g_pasted;
    g_pasted = nil;
    return s ?: UIPasteboard.generalPasteboard.string;
}
