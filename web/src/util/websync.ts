// GB: Telegram's own sites use this to learn whether the visitor is signed in to
// their web app. This client is not one of them, so nothing is loaded or sent.
export const forceWebsync = (_authed: boolean): Promise<void> => Promise.resolve();

export function stopWebsync() {}

export function startWebsync() {}

export function clearWebsync() {}
