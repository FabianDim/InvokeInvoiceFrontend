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
