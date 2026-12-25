#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace nhl::online {

// A game invite from a friend waiting for an answer (the F1 Friends tab asks): who sent it,
// and what to, when the server knows the sender's mode ("a Versus game"; else ""). `league`:
// a GM Connected league invite (what = "their GM Connected league <name>"), which is only
// shown: the league is joined from GM Connected > Search Leagues.
bool PendingInvite(std::string* from, std::string* what = nullptr, bool* league = nullptr);
// Accepting tells the game, which then joins the inviter (XN_LIVE_INVITE_ACCEPTED); a
// league invite is only taken off the screen.
void AnswerInvite(bool accept);  // the oldest one waiting

// Every invite waiting, oldest first, with what our server tells about it (tunnel kinds 8, 15 and 22;
// documentation/online/client-online.md). One that ran out, was replaced or withdrawn is not in it.
enum class InviteKind : uint8_t { Unknown = 0, Friendly = 1, LeagueGame = 2, League = 3 };
struct ReceivedInvite {
  uint32_t id = 0;
  std::string name;  // the sender's
  InviteKind kind = InviteKind::Unknown;
  std::string league;  // GM Connected: the league's name, "" when not known
  int seconds = -1;    // left; -1 not known
  bool later = false;  // put off (InviteLater)
};
std::vector<ReceivedInvite> ReceivedInvites();
void AnswerInvite(uint32_t id, bool accept);  // nothing when it stands no longer
void InviteLater(uint32_t id);
// For tests (shared/diagnostics/dev_pad.cpp, "invite"): as if one had arrived.
void TestInvite(InviteKind kind, const std::string& name, int seconds, const std::string& league);
// The same accepted-invite flow, for Blaze game `game_id` with no inviter: the game's own
// invite handling sends the JoinGame (online/client/spectating/observer_session.cpp, RequestSpectate).
void AcceptGameInvite(uint32_t game_id);

// The Guide's friends list, which Online Team Play's "Invite Friends" opens
// (XamShowFriendsUI): the overlay shows it while open and sends the invites.
struct InviteFriend {
  uint64_t xuid = 0;
  std::string name;
  bool online = false;
  // 0 not invited, 1 sending, 2 delivered, 3 not in the game, 4 no answer
  int invite = 0;
};
bool InvitePickerOpen();
// The game was handed a right-stick press (shared/input/input_block.cpp): only a friends
// list the game asks for right after opens.
void NoteInviteButton();
// The left stick in the online menus (not in gameplay) opens the invite list itself
// instead of the game's own friends screen, whose rows draw empty
// (shared/input/input_block.cpp keeps the press from the game).
bool LeftStickInvites();
// The same for the right stick, without a RinkSide account. A game of our server has two
// places: with the opponent there the stick is the game's ("View Gamer Card").
bool RightStickInvites();
void OpenInvites();
// Whether there is a game session to invite friends to (the list says to create one first).
bool HasInviteSession();
// False while the server is still sending the list.
bool InvitePickerFriends(std::vector<InviteFriend>* out);
void InviteToGame(uint64_t xuid);
void CloseInvitePicker();
// Asks the server for the list again, for InvitePickerFriends outside the picker (the F1 menu).
void RefreshFriends();
// Tells the game that the system's own menu is over it, as the Xbox did for the Guide: a match pauses.
void NotifySystemUi(bool open);

// Whether this console is in a game against a friend: the game it joined from an
// accepted invite, or the one it invited a friend to (an invite marks the game
// it's in, or else the next one joined within a few minutes), until that game is
// left. The overlay only offers the engine tunables there.
bool InFriendGame();

}  // namespace nhl::online
