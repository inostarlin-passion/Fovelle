#include "axrpreview.h"

#import <AppKit/AppKit.h>
#import <QuickLookUI/QuickLookUI.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

@interface FovelleAXRPreviewProvider : QLPreviewProvider <QLPreviewingController>
@end

@implementation FovelleAXRPreviewProvider
- (void)providePreviewForFileRequest:(QLFilePreviewRequest *)request
                   completionHandler:(void (^)(QLPreviewReply *, NSError *))handler
{
    const auto preview = copySonyAXRPreview((__bridge CFURLRef)request.fileURL, 4096);
    if (!preview) {
        handler(nil,
                [NSError errorWithDomain:NSCocoaErrorDomain
                                    code:NSFileReadCorruptFileError
                                userInfo:nil]);
        return;
    }
    NSBitmapImageRep *bitmap = [[NSBitmapImageRep alloc] initWithCGImage:preview];
    const CGSize size = CGSizeMake(CGImageGetWidth(preview), CGImageGetHeight(preview));
    CGImageRelease(preview);
    QLPreviewReply *reply = [[QLPreviewReply alloc]
            initWithDataOfContentType:UTTypePNG
                          contentSize:size
                    dataCreationBlock:^NSData *(QLPreviewReply *, NSError **error) {
                        NSData *data = [bitmap representationUsingType:NSBitmapImageFileTypePNG
                                                            properties:@{ }];
                        if (!data && error)
                            *error = [NSError errorWithDomain:NSCocoaErrorDomain
                                                         code:NSFileReadUnknownError
                                                     userInfo:nil];
                        return data;
                    }];
    handler(reply, nil);
}
@end
