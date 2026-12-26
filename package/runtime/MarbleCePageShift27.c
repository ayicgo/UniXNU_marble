/* CoreEntitlements keeps the 16 KiB kernel stack-window ABI.
 * AppleMobileFileIntegrity's reviewed GOT site in the iOS 27 fileset binds to
 * this symbol; keep it alongside the archived MarbleSystemOS object. */
__attribute__((used)) const unsigned int native_ios27_ce_page_shift = 14;