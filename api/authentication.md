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

Deploy the backend before distributing the desktop update. Old desktops cannot
complete verification; users of those versions must upgrade for new signups.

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
