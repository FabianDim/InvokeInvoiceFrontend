# Business invitations and access

These account-backed routes use the existing bearer session and API version
header. They are not available in demo mode. IDs are 24 hexadecimal characters.
The existing `GET /business/list` response adds `AccessRole` (`owner` or
`member`) to each business selectable by the account.

| Method and route | Input | Successful response |
| --- | --- | --- |
| `GET /business/access` | Query `BusinessID` | `{limit, used, members, invitations}`. Each listed entry is `{_id, Email}`. |
| `POST /business/access/invite` | `{BusinessID, Email}` | Creates a pending invitation. |
| `POST /business/access/remove` | `{BusinessID, AccessID}` | Removes the active member or cancels the pending invitation. |
| `GET /business/invitations` | None | Array of pending `{_id, BusinessName}` invitations for the signed-in verified email. |
| `POST /business/invitations/accept` | `{InvitationID}` | Accepts an invitation for that verified email. Refresh the business list after success. |

Only owners can manage access to their businesses. The seat count is across all
businesses owned by the signed-in account; the returned lists are scoped to the
selected business. Entries denied after a downgrade can include
`Suspended: true`; they can still be removed by the owner. Active members and pending invitations occupy seats; the
owner does not. Basic has 5 invited seats and Executive has 1,000. Pending
invitations expire after 14 days; the app does not send invitation emails.
Business invitations are deliberately not transferable through a link or code.
Staff can work on business records; changing business settings and managing
access are owner actions.
