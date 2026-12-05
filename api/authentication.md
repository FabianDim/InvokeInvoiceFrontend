# Email verification

All endpoints accept JSON and the existing `X-Invoice-API-Version: 1` header.

- `POST /auth/signup`: `{email, password, firstName, lastName}`. A successful
  signup returns HTTP 201 with `{ok: true, verificationRequired: true,
  expiresIn: 600, resendAfter: 60}`. It does not authenticate the account.
- `POST /auth/verify-email`: `{email, code}` where `code` is a six-digit string
  (preserve leading zeroes). Returns `{ok: true}` on success. The user then logs
  in normally. Invalid, expired, exhausted, and already-used codes return 400.
- `POST /auth/resend-verification`: `{email}`. Returns HTTP 200 with the same
  verification metadata. The response is identical for unknown, verified, and
  temporarily limited accounts, so it does not reveal whether an email exists.
- `POST /auth/login`: correct credentials for an unverified account return 403
  with `code: "email_verification_required"` and no session token.

Codes expire exactly 600 seconds after issuance, are single use, and allow five
attempts. A resend invalidates the previous code. There is a 60-second minimum
between sends and a maximum of five sends per account per hour. These limits and
code state are persistent. Additional peer limits return 429 with `Retry-After`.

Email delivery failures return 503. If the account was created,
`verificationRequired: true` allows the desktop to offer verification and resend
without attempting to create another account. Email and password stay unchanged
when someone requests another code. Existing accounts created before this feature
retain access; new accounts always start unverified.

## Email sign-in verification and trusted devices

Phone/SMS verification is not enabled. New and existing accounts use password
plus an email sign-in code. No Twilio credentials or phone number are required.
Signup email verification remains a separate activation step.

`POST /auth/login` accepts `{email, password, deviceId, remember,
trustedDeviceToken}`. `deviceId` is a random 32-character lowercase hexadecimal
installation identifier, not a hardware fingerprint. `remember` defaults to true;
clients should offer an explicit checkbox and omit a saved grant when unchecked.
The password is checked on every sign-in.

Without a valid trusted-device grant, login sends a six-digit email code and
returns HTTP 202 with `{ok: true, step: "email", challenge, expiresIn: 600,
resendAfter: 60}`. The 64-character challenge is not a bearer session and cannot
access account data. Keep it only for the pending sign-in.

`POST /auth/verify-login` accepts `{challenge, code}`. On success it returns HTTP
200 with `{ok: true, token, user}`. The code expires after 10 minutes, allows five
attempts, and is consumed atomically once, including concurrent submissions.
Invalid, expired, exhausted and already-used challenges return 400. Start login
again to resend; the previous challenge becomes invalid. Sends are limited to
one per minute and five per account per hour, persisted across backend restarts.
Additional peer/account limits return 429 with `Retry-After`; mail/database
failures return 503 and never bypass email verification.

When requested with a valid device identifier, successful verification also
returns `trustedDeviceToken` and `trustedDeviceExpiresAt`. The random token is
stored hashed by the server and bound to the account, device ID and password
version. Its fixed lifetime is 30 days. Valid grants allow password sign-in to
return HTTP 200 directly, without another email or a renewed grant. A new device,
expired/invalid token, password change or password reset requires email again.
The account session itself lasts eight hours and is invalidated on backend restart.

Desktop grants are stored through QtKeychain in the operating system credential
store; passwords are never saved. Website grants and pending challenges are
Secure, HttpOnly, SameSite=Strict cookies, unavailable to browser JavaScript.
Normal logout ends the session but retains the optional device grant.

Publish the compatible desktop and website before enforcing this backend flow.
Older desktops cannot complete a 202 sign-in challenge and must update. Do not
activate a password-only bypass to accommodate older clients.

## Password changes

For forgotten passwords, open `https://invokesystems.app/reset-password/` from the sign-in screen. The website requests a 15-minute, single-use email link using `POST /auth/request-password-reset` with `{email}` and completes recovery using `POST /auth/reset-password` with `{token, newPassword}`. No session is created; all existing sessions are revoked and the user signs in again. The app never receives or stores the reset token. The same 12-character/72-byte password policy described below applies. Unknown, unverified and rate-limited accounts receive a generic request response.

`POST /auth/change-password` requires a bearer session and JSON strings
`{currentPassword, newPassword}`. It verifies the current password against the
signed-in account. Passwords are never trimmed. The new password must differ,
contain at least 12 Unicode characters, fit within bcrypt's 72-byte UTF-8 limit,
and contain no NUL characters. The current password must be nonempty, at most
72 UTF-8 bytes, and contain no NUL characters.

Success returns `{ok: true}` with `Cache-Control: no-store`. All existing sessions,
including the caller's and sessions in other backend processes, become invalid.
The desktop clears its session and returns to login. A persistent password version
is checked on protected requests; it is captured with the password hash during
login so a concurrent password change cannot authenticate an old password under
the new version. Accounts without a version remain compatible until a change.

Invalid input returns 400, incorrect/currently changed credentials return 403,
missing or expired sessions return 401, and database failures during the change
return 503. Five attempts per account per backend process are allowed per minute;
exceeding this returns 429 with `Retry-After`. If session-version validation cannot
reach the database, protected requests fail closed with 401.
