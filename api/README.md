# Invoke Invoice API 1

Base URL: `https://invoice-backend-app-69d26786220b.herokuapp.com`.
Send `X-Invoice-API-Version: 1` and JSON content type for POST requests.
Unsupported versions return HTTP 400 with `code: unsupported_api_version`.
Account routes accept an absent header as legacy API 1.

## Six-hour demo sessions and export

Start with `POST /demo/session` and an empty JSON object. The backend returns a fresh
256-bit random `token`, a non-secret `sessionId`, server UTC `createdAt` and `expiresAt`
timestamps, and `remainingSeconds`. Neither tokens nor timestamps can be chosen or
resumed by a client. The absolute lifetime is six hours; activity never renews it.
Send the token only in `X-Demo-Session`, never in an account Authorization header,
URL, JSON snapshot, persistent settings or logs. `GET /demo/session` validates the
same session without extending it. `POST /demo/logout` revokes it. All responses
use `Cache-Control: no-store`. A backend restart revokes process-local demo tokens.

`POST /demo/invoices/pdf` requires that header and a top-level `DemoSessionId` matching
its `sessionId` in the version 2 snapshot ([demo-invoice.json](demo-invoice.json)).
Missing, expired, revoked or invalid tokens return 401 (`code: demo_expired`);
a different snapshot session returns 403. Expiry is checked again after rendering.
It returns `application/pdf`. No account or database access occurs. The client owns
the output filename and local save. Do not send passwords, tokens or file paths in
the snapshot. Saved demo invoices use this same protected route.

New-session requests are limited to 30/hour per direct peer and 300/hour per process,
with a 4,096-session capacity. The app keeps records only in memory with unique
session-prefixed IDs, rejects imported saved record IDs and clears forms/history on
exit or expiry. Online checks run each minute and on activation; a 90-second local
lease fails closed when the service cannot be reached. Starting again while active
does not reset the deadline. Requests/results from an older session are discarded.

This bounds each demo session, not a person's lifetime trial. Someone can explicitly
start an empty new demo or re-enter information. A modified client or exported files
cannot be controlled by local token checks; preventing repeat trials requires a
verified account or another server-enforced identity policy. Old desktop releases
without demo tokens can no longer export after this backend change. Ship the new
client with or immediately after the backend; do not retain an anonymous fallback.

Supported fields are copied into a fresh snapshot and totals are recalculated.
Unknown fields, IDs, supplied totals and legacy flags cannot select account records
or files. Logos are embedded base64 PNG/JPEG data; remote URLs are never fetched.

Limits: 8 MiB JSON; 1–100 items; integral quantity 1–1,000,000; price 0–1,000,000,000;
16 MiB PDF; logos at most 2048 pixels per side before normalization. Names, dates and
invoice number are required. Dates use ISO `YYYY-MM-DD`; payment terms are `COD`,
`14` or `30`. Boolean and numeric fields must have their JSON types.

Errors are JSON with `error`: 400 invalid input, 413 oversized input/output, 415 wrong
content type, 429 quota exhausted with `Retry-After` seconds, 500 render failure,
503 service unavailable. Quotas are 10 requests/minute per direct peer and 60/minute
per process; counters reset on restart. Forwarded IP headers are ignored, so users
behind a reverse proxy conservatively share its peer quota. The application body
check happens after Qt receives the body; configure an ingress upload limit too.

The desktop stages stock/history changes until a valid PDF is saved atomically.
Failures leave local data unchanged. Completed invoice retries do not deduct stock
again. Changing session, business or invoice invalidates pending export results.

## Account routes

`POST /auth/login` accepts `email` and `password`, returning `ok`, `token`, and `user`
(including `_id`). Send `Authorization: Bearer <token>` for protected routes.
Tokens expire after eight hours and are revoked by `POST /auth/logout`.
`POST /auth/signup` creates an account. The desktop keeps tokens in memory.

| Method | Route | Purpose |
| --- | --- | --- |
| GET | `/` | Service version; anonymous |
| GET | `/business/list` | Session-owned businesses |
| GET | `/business/items?BusinessID=...` | Business, clients and stock |
| GET | `/stock/list?BusinessID=...` | Business stock |
| POST | `/data/business`, `/data/client`, `/data/stock` | Create owned records |
| POST | `/business/update`, `/client/update`, `/stock/update` | Edit owned records |
| POST | `/business/invoice-settings` | Invoice numbering and preferences |
| POST | `/invoices/invoice_start` | Start an invoice for an owned business/client |
| POST | `/invoices/stock-list` | Finalize, archive and return PDF bytes |
| GET | `/invoices/list?BusinessID=...&offset=0` | Archived invoices |
| POST | `/invoices/payment` | Set `Paid` using `BusinessID` and `InvoiceID` |
| GET | `/invoices/pdf?BusinessID=...&InvoiceID=...` | Regenerate an account PDF |

Account IDs are ObjectId hex strings. Demo IDs never grant access to account records.
Account stock changes and rendering remain server-authoritative. Stock shortages
return HTTP 409 with `code: stock_shortage` and an `items` array. JSON field names
are case-sensitive. The public client source describes existing account payloads.

## Stock product IDs

Stock create, update and list payloads also support an optional `ProductID` text
field (up to 100 characters). It is a user-entered product code/SKU, separate from
the record's `_id`. Leading zeros are preserved and surrounding whitespace is
trimmed. Omitting it on update preserves the existing value; an empty string
clears it. Existing stock without this field is returned with an empty Product ID.

## Customer details

The desktop calls clients **Customers**. Existing `/data/client`, `/client/update`,
`clients`, and `ClientID` API names are unchanged. `Name` is the display name;
`ContactName`, `Email`, `Phone`, and `Address` remain the invoice-facing fields.

Customer create, update, and list payloads also support an optional `CustomerDetails`
object. It contains `Type` (`Business` or `Individual`), `CompanyName`, `Salutation`,
`FirstName`, `LastName`, `Mobile`, `Website`, `BillingAddress`, `ShippingAddress`,
`Contacts`, and `Remarks`. Address objects contain `Attention`, `Country`, `Street1`,
`Street2`, `City`, `State`, `Postcode`, `Phone`, and `Fax`. Each of up to 20 additional
contacts contains `Salutation`, `FirstName`, `LastName`, `Email`, `Phone`, and `Mobile`.
Custom fields are not supported. Optional text may be blank. Ordinary fields have a
200-character limit; street lines and website allow 2,000; remarks allow 10,000.
Invalid types, websites, contact emails, or limits return HTTP 400.

Omitting `CustomerDetails` during an update preserves existing metadata. Supplying
it replaces that object; an empty `Contacts` array clears additional contacts.
The desktop derives the invoice address from the billing address. Shipping details,
additional contacts, mobile, website, and remarks are not added to invoice PDFs.
Existing records remain editable without guessing first/last-name or address parts.

Deploy the backend with `CustomerDetails` support before distributing the updated
desktop; older servers do not persist this additional metadata.

## Record deletion

`POST /client/delete` and `POST /stock/delete` require a bearer session and
`{BusinessID, _id}`. Both IDs must be MongoDB ObjectIDs. The business must belong
to the signed-in user and the record must belong to that business. Success returns
`{ok: true}`; unavailable or foreign records return 404, invalid input returns 400,
missing sessions return 401, and database failures return 503. No business or
invoice deletion endpoint exists.

Deletion removes the record and its business ID-array reference in a MongoDB
transaction. Stock deletion also removes customer price overrides for that item.
A replica set is required, as for invoice completion. Existing invoice snapshots
are retained. Customers needed by invoices with missing or empty snapshots cannot
be deleted (400), preserving legacy PDF exports. The desktop asks for confirmation,
keeps rows on failure, and refreshes after success. Demo deletion uses in-memory
records with the same business scoping and keeps invoice history.

See [authentication.md](authentication.md#password-changes) for password changes.
Deploy the matching backend before distributing the desktop update.

## Saved invoice details and overdue reminders

Use an ordinary signed-in bearer for both reads. The server checks the selected
business and the invoice owner's access scope. Responses are private and must
not be cached.

* `GET /invoices/details?BusinessID=…&InvoiceID=…` returns one saved invoice with
  its `_id`, `BusinessID`, `Business`, `Client`, `Items`, amounts and payment state.
  Current alternate contacts belong to that exact customer. The app checks both
  IDs and discards late replies after a new selection or session change.
* `GET /invoices/list?format=overdue&BusinessID=…&before=YYYY-MM-DD&offset=0`
  returns the usual invoice summaries, marked with `format: "overdue"`. It only
  includes unpaid invoices due strictly before the given local calendar date.
  Advance the offset by the number of returned invoices while `has_more` is true.
  Dismissing an alert is local to the device and never changes a saved invoice.

## Remember Me (desktop opt-in)

`POST /auth/login` accepts `remember: true` with `rememberVersion: 1` from
clients that can safely store an optional `rememberToken`. The response still
includes the ordinary `token` and `user`. A successful opt-in adds a separate
`rememberToken` and fixed UTC `rememberUntil` (one calendar month from sign-in).
If remembering is unavailable, sign-in still succeeds for the current session.
Older clients and unchecked sign-ins do not receive a durable credential.

Send the remembered credential only as a Bearer token to `POST /auth/resume`
or `POST /auth/logout`. Resume returns a new ordinary bearer, the same fixed
deadline, and the public profile. It never extends the deadline. Ordinary
bearers still last at most eight hours; remembered sign-ins can reopen the
app to resume without a password. Business routes do not accept the durable
credential. A logout revokes it, and changing or resetting the password or
deleting the account makes it invalid. HTTP 401 on resume means the stored
credential must be discarded; a connection or service failure is retryable.

The desktop stores the remembered credential only in QtKeychain, with
insecure fallback disabled. Non-secret settings choose the keychain entry.
No password or ordinary access token is persisted. On Linux a working
system secret service is needed; otherwise sign-in is not remembered.

See [Business invitations and access](business-access.md) for staff membership.

### Sign out on all devices

`POST /auth/logout-all` requires an ordinary signed-in bearer and an empty
JSON object. The server uses the authenticated account, not an account ID
from the request. An acknowledged `{"ok":true}` invalidates existing access
tokens and Remember Me grants for that account only, including this device.
New password sign-ins can create fresh sessions; the account password is not
changed. In-flight operations already authorized may finish. Responses are
not cached. A stale or absent bearer returns 401; a service error does not
confirm sign-out. The desktop clears its local saved login on success.
