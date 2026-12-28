// Internal implementation included by window.m after ZrView/ZrLinkElement are defined.
// Rich-text children share native fragment geometry, including passive tooltip descriptions.
typedef struct { void *view; void *array; void *old; void *fresh; } zr_link_collect;
static void collect_link(void *user, const zw_link *l) {
    zr_link_collect *c = (zr_link_collect *)user;
    ZrView *view = (__bridge ZrView *)c->view;
    NSMutableArray *out = (__bridge NSMutableArray *)c->array;
    NSDictionary<NSString *, NSAccessibilityElement *> *old = (__bridge NSDictionary *)c->old;
    NSMutableDictionary<NSString *, NSAccessibilityElement *> *fresh = (__bridge NSMutableDictionary *)c->fresh;
    if (l->rect_count == 0 || !l->rects) return; // dropped by an ellipsis: nothing to point at
    float x0 = l->rects[0].x, y0 = l->rects[0].y, x1 = x0 + l->rects[0].w, y1 = y0 + l->rects[0].h;
    for (uint32_t i = 1; i < l->rect_count; i++) {
        x0 = fminf(x0, l->rects[i].x);
        y0 = fminf(y0, l->rects[i].y);
        x1 = fmaxf(x1, l->rects[i].x + l->rects[i].w);
        y1 = fmaxf(y1, l->rects[i].y + l->rects[i].h);
    }
    NSString *key = l->stable_id ? [NSString stringWithFormat:@"t:%u:%u:%u:%u:%u:%u", l->node_index, l->node_generation, l->child_index, l->child_generation, l->table_generation, l->stable_id] : [NSString stringWithFormat:@"l:%u:%u:%u:%u", l->node_index, l->node_generation, l->table_generation, l->link_index];
    ZrLinkElement *e = (ZrLinkElement *)old[key];
    if (!e) e = [[ZrLinkElement alloc] initWithView:view node:l->node_index generation:l->node_generation table:l->table_generation link:l->link_index child:l->child_index childGeneration:l->child_generation stableId:l->stable_id];
    [e setEnabledState:l->enabled != 0];
    fresh[key] = e;
    NSString *label = [[NSString alloc] initWithBytes:l->label length:l->label_bytes encoding:NSUTF8StringEncoding];
    NSString *href = [[NSString alloc] initWithBytes:l->href length:l->href_bytes encoding:NSUTF8StringEncoding];
    e.accessibilityRole = l->role == ZW_TEXT_ROLE_TEXT ? NSAccessibilityStaticTextRole : l->role == ZW_TEXT_ROLE_BUTTON ? NSAccessibilityButtonRole : NSAccessibilityLinkRole;
    e.accessibilityHelp = l->description_bytes ? [[NSString alloc] initWithBytes:l->description length:l->description_bytes encoding:NSUTF8StringEncoding] : @"";
    e.accessibilityTitle = label ? label : @"";
    e.accessibilityLabel = label ? label : @"";
    e.accessibilityURL = href.length ? [NSURL URLWithString:href] : nil;
    e.accessibilityParent = view;
    e.accessibilityFrame = [view screenRectOfViewRect:(zw_rect){x0, y0, x1 - x0, y1 - y0}];
    NSRect first = [view screenRectOfViewRect:l->rects[0]];
    NSRect nativePoint = [view screenRectOfViewRect:(zw_rect){l->activation_x, l->activation_y, 0, 0}];
    [e setNativeActivation:l->stable_id ? nativePoint.origin : NSMakePoint(NSMidX(first), NSMidY(first)) available:l->role != ZW_TEXT_ROLE_TEXT && (!l->stable_id || l->has_activation)];
    [out addObject:e];
}
