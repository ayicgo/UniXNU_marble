// Minimal host-side declarations for the UIKit objects referenced by
// MarbleIdleAperture.inc. The display-radius test supplies its own UIScreen.
#import <Foundation/Foundation.h>
@class UIScreen, UIWindow, CALayer, UIColor;
@protocol UICoordinateSpace <NSObject>
@property(nonatomic, readonly) CGRect bounds;
- (CGRect)convertRect:(CGRect)rect fromCoordinateSpace:(id<UICoordinateSpace>)coordinateSpace;
@end
typedef NS_ENUM(NSInteger, UISceneActivationState) {
    UISceneActivationStateUnattached = -1,
    UISceneActivationStateForegroundActive = 0,
};
@interface UIWindowSceneGeometry : NSObject
@property(nonatomic, readonly) id<UICoordinateSpace> coordinateSpace;
@end
@interface UIScene : NSObject
@property(nonatomic, readonly) UISceneActivationState activationState;
@end
@interface UIWindowScene : UIScene
@property(nonatomic, readonly) UIScreen *screen;
@property(nonatomic, readonly) NSArray<UIWindow *> *windows;
@property(nonatomic, readonly) UIWindowSceneGeometry *effectiveGeometry;
@end
@interface UIApplication : NSObject
@property(nonatomic, readonly) NSArray<UIScene *> *connectedScenes;
@end
@interface UIWindow : NSObject
@property(nonatomic) CGFloat windowLevel;
@property(nonatomic, readonly) UIWindowScene *windowScene;
@property(nonatomic, getter=isHidden) BOOL hidden;
@property(nonatomic) BOOL userInteractionEnabled;
@property(nonatomic) BOOL accessibilityElementsHidden;
@property(nonatomic, getter=isOpaque) BOOL opaque;
@property(nonatomic) BOOL clipsToBounds;
@property(nonatomic) CGRect frame;
@property(nonatomic, strong) UIColor *backgroundColor;
@property(nonatomic, readonly) CALayer *layer;
- (instancetype)initWithWindowScene:(UIWindowScene *)windowScene;
- (void)release;
@end
@interface UIColor : NSObject
@end
