// A picture or a video of the app into the photo library.
#import "zh_ios.h"

#if !ZH_USE_PHOTOS
uint64_t zh_ios_save_caps(void) { return 0; }
bool zh_ios_save(NSString *op, NSDictionary *a, zh_answer done) { (void)op; (void)a; (void)done; return false; }
#else
#import <Photos/Photos.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

uint64_t zh_ios_save_caps(void) { return ZH_CAN_SAVE_PHOTO; }

bool zh_ios_save(NSString *op, NSDictionary *a, zh_answer done) {
    if (![op isEqualToString:@"SavePhoto"]) return false;
    NSString *path = a[@"path"];
    if (![NSFileManager.defaultManager isReadableFileAtPath:path]) { done(ZH_ANSWER_OK, @"Missing"); return true; }
    NSURL *file = [NSURL fileURLWithPath:path];
    UTType *type = [UTType typeWithFilenameExtension:file.pathExtension];
    bool video = [type conformsToType:UTTypeMovie];
    if (!video && ![type conformsToType:UTTypeImage]) { done(ZH_ANSWER_FAILED, @"neither a picture nor a video"); return true; }
    zh_apple_when(@"AddPhotos", done, ^{
        // The library copies the file on a thread of its own.
        [PHPhotoLibrary.sharedPhotoLibrary performChanges:^{
            if (video) [PHAssetChangeRequest creationRequestForAssetFromVideoAtFileURL:file];
            else [PHAssetChangeRequest creationRequestForAssetFromImageAtFileURL:file];
        } completionHandler:^(BOOL ok, NSError *e) {
            if (ok) done(ZH_ANSWER_OK, nil);
            else done(ZH_ANSWER_FAILED, e.localizedDescription ?: @"the library does not take it");
        }];
    });
    return true;
}
#endif
