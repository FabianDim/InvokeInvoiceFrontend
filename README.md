# Invoke Business Management System

Public C++20 / Qt 6 desktop frontend and API contract for Invoke Business Management System by Invoke Systems.
The HTTP server, MongoDB services and production PDF engine live in the private
`FabianDim/InvokeInvoiceBackend` repository. This project builds without its source.

## Demo

Choose **Try a demo invoice**. Business, client, stock and invoice records stay in
memory. PDF export sends the invoice snapshot, including contact/payment details
and any logo, to `POST /demo/invoices/pdf`. A demo requires internet but no account.
The backend issues a new random token with a fixed six-hour expiry. Tokens stay only
in memory. Every new demo starts empty with a different record namespace; saved
records cannot be imported into another demo. The app verifies the session every
minute and on activation, and ends it if verification fails or its short lease expires.
Backend exports require the token and matching session ID, even if the app is frozen
or its clock is changed. Expiry clears temporary records and returns to sign-in.
The service does not persist demo records in an account or database. Rendering uses
a temporary directory which is removed after the request. Use sample demo details.

Failed downloads or local saves leave the existing PDF, stock and history unchanged.
Retries do not deduct stock twice. Exiting the demo clears its records; exported
PDFs remain on your computer. The demo supports up to 100 lines and an 8 MiB request.

## Invite people to a business

Choose a business you own and open **Manage business access** to create an
invitation or remove existing access. Basic includes 5 invited seats and
Executive includes 1,000, shared across businesses you own. The owner is not a
seat; active members and pending invitations use seats. Invitations expire after
14 days. Tell the invitee to verify that same email address, sign in and open
**Business invitations** to accept; the app does not send an email. Invited
members can work on invoices, customers and stock without owning the business
or controlling its settings or membership.

## Build on Windows

Install Visual Studio 2022 or newer with C++ desktop tools, CMake, Ninja and Git.
In an x64 Developer PowerShell, set `VCPKG_ROOT` to a bootstrapped vcpkg checkout:

```powershell
git clone https://github.com/FabianDim/InvokeInvoiceFrontend.git
cd InvokeInvoiceFrontend
$env:VCPKG_ROOT = 'C:/dev/vcpkg'
cmake --preset x64-release
cmake --build --preset x64-release --parallel 2
& ./out/build/x64-release/InvokeInvoiceSystem.exe
```

The manifest pins dependencies. Qt is installed by vcpkg. For a standalone EXE,
use `x64-static-release`, then run:

```powershell
./.github/scripts/package-frontend.ps1 -Version 0.2.0 -BuildDirectory out/build/x64-static-release -Static
```

The executable and settings retain the legacy `InvokeInvoiceSystem` identifier for compatibility.
For day-to-day development, double-click **Start Development.cmd**. It builds
the latest local source with `x64-relwithdebinfo` and opens that exact EXE only
after a successful build. Close the development app before rebuilding it.
Debug and RelWithDebInfo builds never hand off to cached releases or check for
release updates. The window displays a development-build indicator. Release
builds retain the signed updater; `--development` explicitly disables it for
one launch. Backend selection still follows `INVOICE_API_URL` as described below.

The default API is `https://invoice-backend-app-69d26786220b.herokuapp.com`.
When launching the frontend with VS Code's CMake Tools debugger in the combined
workspace, it uses `http://127.0.0.1:1234` instead. Start the local backend first;
it listens on that address by default. For other launch methods, set
`$env:INVOICE_API_URL = 'http://127.0.0.1:1234'` before launching the app.
Other URLs must use HTTPS. The frontend never starts an embedded server and needs
no MongoDB credentials. Account requests and demo exports use the same service URL.

## Tests

Customer creation and editing use Overview, Addresses, Contacts, Pricing and Notes
tabs. Billing and shipping addresses are separate; copying billing details is a
one-time copy. A display name is the only required field. Additional contacts and
notes are saved with the customer but are not printed on invoices. Existing
customer records and the `client` API resource names remain compatible. Deploy the
matching backend before using these fields with account records.

```powershell
cmake --build --preset x64-release --target all-tests
ctest --test-dir out/build/x64-release -L local --output-on-failure
python -m unittest discover -s tests -p test_update_signing_keys.py -v
```

FrontendSession tests mock HTTP transport, login, demo export, retries, rate limits,
response limits and session isolation. BusinessSession tests forms and local records.
BusinessAccess tests Dashboard invitations, seat limits and access changes.
Update and Logging cover signed updates and logging. No private source or database
is needed. UI capture is opt-in. To test the real backend locally:

```powershell
$env:INVOICE_TEST_DEMO_URL = 'http://127.0.0.1:1234'
& ./out/build/x64-release/FrontendSessionTests.exe hosted_backend_roundtrip
```

## API and releases

[api/README.md](api/README.md) documents the interface; [api/openapi.json](api/openapi.json)
defines hosted demo export. Clients send `X-Invoice-API-Version: 1`. API compatibility
is independent of frontend/backend release numbers. The backend vendors a pinned
contract copy, so both repositories build independently.

Work goes through a feature PR into `Development`, then a `Development` PR into
`main`. The main ruleset requires **All available tests** and **Development PR
required**, with no bypass, force pushes or branch deletion. Every push to
`Development` runs the frontend CTest suites and signing tests. Main promotions
wait for successful test evidence from the exact Development commit and merge
tree; changed files or expired evidence require a new successful Development run.

Every push to `main` automatically builds and publishes a signed Windows EXE.
The version is the manifest version plus the release workflow run number in the
patch component; reruns keep their version and never overwrite a published release.
An explicit `vMAJOR.MINOR.PATCH` tag also supports a manually selected version.
`INVOICE_UPDATE_SIGNING_KEY` is a private repository secret;
only the public trust key is committed. Deploy additive API changes before releasing
the frontend that needs them.

Updates now use `FabianDim/InvokeInvoiceFrontend` releases. Previously installed apps
still point at the old repository and need one manual installation of a new frontend
release. Once the old repository is private, its public update feed is unavailable.
Existing invoice work remains usable.

In-app updates verify the signed manifest, checksum and startup before offering a
restart. The update helper confirms the running process and destination, waits for
that process to exit, then atomically replaces the EXE at its existing path. A
temporary backup restores the old EXE if replacement or the installed startup check
fails. Successful updates restart the same path and remove their staging files and
temporary backup. Saved data and shortcuts are preserved. The app folder must be
writable by the current user; updates never request administrator elevation.

Older versions may perform one final cached-folder handoff when first acquiring
this updater. Subsequent updates replace that active cached copy in place and
refresh its signed metadata, so the original launcher's shortcut continues working.
Previously downloaded copies outside that installation are not deleted.

`UpdateTests` covers rollback, tampering, concurrent update locks and cached metadata.
On Windows, a test-only helper exercises the real process handoff, validates the
parent executable, rejects invalid signatures and unrelated destinations, restarts
the same path, and checks staging cleanup. Test keys and root overrides exist only
in that fixture's invocation; the shipped app uses its compiled trust key and fixed
per-user update root.

This repository starts with fresh history and contains no server/PDF implementation.
Pre-split UI edits were preserved. The original local working folder remains a backup.

## License

GNU GPL v3. See [LICENSE](LICENSE).

New-account email verification uses Resend on the backend. The desktop prompts for a
six-digit code and supports resending and resuming verification after login. See
[the authentication API](api/authentication.md) for expiry, limits, and rollout.

Account Settings includes current, new and confirmation password fields. Changing
password signs out all existing sessions. Business records includes confirmed
customer and stock deletion; businesses cannot be deleted. Saved invoice history
is retained, and customers required by legacy invoices are protected. These features
require the matching backend deployment. FrontendSession and BusinessSession tests
cover password validation, HTTP failures/retries, session clearing, deletion
confirmation, demo isolation, history preservation and stale responses.

### Google sign-in

Select **Sign in with Google** for an Invoke account created with Google, or
the Google button on **Create your account** to create a new one using a
verified Gmail or Google Workspace address. Approve in your regular browser, then return to the app.
Existing accounts created with an Invoke password continue to sign in with that
password. The sign-in page's **Remember me** option works for either sign-in
method. Google sign-in requires the server to be configured; the desktop
contains no Google secret.

The Google sign-in button uses an unmodified [pre-approved Google branding asset](https://developers.google.com/identity/branding-guidelines#download-pre-approved-brand-icons).

To use website billing with a Google-created account, open **Account settings**, enter a new password and confirmation, and select **Set website password with Google**. Confirm the same Google account in your browser. This keeps Google sign-in available and signs out all older sessions. Use your Invoke email and website password on the pricing page. To replace it, repeat the desktop Google confirmation rather than using email password reset.
