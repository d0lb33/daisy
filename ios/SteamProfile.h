/* The Steam profile of the game's owner: what Steam on the Mac confirmed during the build. ios/SteamProfile.m */
#import <Foundation/Foundation.h>
extern const uint32_t pe2_ios_steam_appid;
/* The profile in the Keychain, or else the one in the app, which is then kept in the Keychain. nil: none for this game. */
NSDictionary *daisy_steam_profile(BOOL *stored);
OSStatus daisy_steam_keep(NSDictionary *profile);
uint64_t pe2_ios_steam_id(void);          /* the owner's Steam ID, or 0 without a profile (64-bit games) */
