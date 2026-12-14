Quassel IRC
===============

[![Quassel CI Build Status][ci-badge]][ci-status-page]

> [!WARNING]
> **This is an unofficial fork, and most of its changes were written with AI assistance (Claude).**
> They are reviewed and tested by the maintainer on a daily-use setup, but not by the Quassel
> developers. Don't report problems with this fork to upstream Quassel, and back up your
> database before running this core against it. For the official project, see
> [quassel/quassel](https://github.com/quassel/quassel).

[Quassel IRC][web-home] is a modern, cross-platform, distributed IRC client,
meaning that one (or multiple) client(s) can attach to and detach from a
central core -- much like the popular combination of screen and a text-based
IRC client such as WeeChat, but graphical.

Not only do we aim to bring a pleasurable, comfortable chatting experience to
all major platforms, but it's free - as in beer and as in speech, since we
distribute Quassel under [the GPL](https://www.gnu.org/licenses/gpl.html), and
you are welcome to download and see for yourself!

## About this fork
Full documentation is in the [wiki](https://github.com/TehPeGaSuS/quassel-qt6/wiki): building,
running the core, [core options](https://github.com/TehPeGaSuS/quassel-qt6/wiki/Core-Options),
[admin tools](https://github.com/TehPeGaSuS/quassel-qt6/wiki/Admin-Tools) and every
[difference from upstream](https://github.com/TehPeGaSuS/quassel-qt6/wiki/Differences-from-Upstream).

This is a personal fork running Quassel on **Qt 6**. It's based on the Qt 6
port from [PR #631](https://github.com/quassel/quassel/pull/631), plus these
fixes and additions:

* **Core:** saving a network with "Use Custom Encodings" off no longer fails
  with an SQL error.
* **Chat view:** timestamp and nick columns size themselves to fit (with an
  optional nick length limit, *Settings → Interface → Chat View*); long nicks
  keep their `<>` brackets when faded.
* **Buffer list:** "Sort alphabetically" stays sorted; *Mark as Read* for
  chats, networks and everything (*View → Mark All Chats as Read*).
* **Topic bar** shows IRC colours and formatting again.
* **Toolbars** show text labels (*View → Toolbars → Show Text Labels*).
* No more crash when applying changes in *Settings → Chat Lists*.
* Translations build with Qt 6.
* 13 stylesheets based on [LoungeChat](https://github.com/TehPeGaSuS/loungechat)'s
  themes (`quassel-*.qss`, see *Settings → Interface → Set stylesheet*; use
  the *Fusion* widget style).

## Building from source
Dependencies on Debian/Ubuntu (tested on Ubuntu 26.04):

```sh
sudo apt install build-essential cmake ninja-build git \
  qt6-base-dev qt6-tools-dev qt6-l10n-tools qt6-5compat-dev \
  qt6-multimedia-dev qt6-svg-dev libqt6sql6-sqlite libqt6sql6-psql \
  libqca-qt6-dev libqca-qt6-plugins libkf6sonnet-dev \
  libldap-dev libboost-dev zlib1g-dev libssl-dev
```

`libqt6sql6-psql` is only needed for a core using PostgreSQL;
`libkf6sonnet-dev` (spell checking) only for the client.

> [!NOTE]
> The core finds its database drivers at runtime: without `libqt6sql6-sqlite`
> or `libqt6sql6-psql` installed it simply won't offer that database at setup
> (no error).

Then:

```sh
git clone --recurse-submodules https://github.com/TehPeGaSuS/quassel-qt6.git
cd quassel-qt6
./build-client.sh [install-folder]   # client only
./build-core.sh   [install-folder]   # core only
```

* The install folder defaults to `~/.local` (binaries in `~/.local/bin`).
  `sudo` is used for the install step only when the folder isn't writable,
  e.g. `/opt/quassel-qt6`.
* The client script adds a menu entry, *Quassel IRC (Qt 6)*, that points at
  the new binary, so it doesn't start a distro Qt 5 client by mistake.
* The core script prints the command line and a systemd `ExecStart=` line.
* To update: `git pull`, run the script again, and restart the core.

## Release notes
You can find the current release notes on the [Quassel IRC homepage][web-home],
as well as in this repository's [`ChangeLog`][repo-changelog].

## Downloading
Official, stable downloads are provided on the [Quassel IRC download page](https://quassel-irc.org/downloads).

Untested, automated builds are available [for Windows](https://nightly.link/quassel/quassel/workflows/main/master/Windows.zip ) and [for macOS](https://nightly.link/quassel/quassel/workflows/main/master/macOS.zip ).  More details at [the nightly.link page](https://nightly.link/quassel/quassel/workflows/main/master ), by `oprypin`.  Or, if you are logged in to GitHub, pick any build from the [GitHub Actions tab][ci-status-page].

Unofficial builds and testing versions are [contributed by several community members](https://bugs.quassel-irc.org/projects/quassel-irc/wiki#Unofficial-builds).

## Quick reference
We recommend reading the [getting started guide on the wiki](https://bugs.quassel-irc.org/projects/quassel-irc/wiki#Getting-started),
but in a pinch, these steps will do.

On first run of the Quassel core, it will wait for a client to connect
and present a wizard that will allow you to create the database and one admin
user for the core-side storage.

Once you've set up Quassel, you may:
* Add more users: `quasselcore --add-user`
* Change the password of an existing user: `quasselcore --change-userpass=username`
* See all available options: `quasselcore --help`

On some systems, you may need to specify `--configdir`, e.g.
`quasselcore --configdir=/var/lib/quassel [command]`.

To learn more, see [the Quassel project wiki](https://bugs.quassel-irc.org/projects/quassel-irc/wiki) for in-depth
documentation.

## Getting involved

IRC is the preferred means of getting in touch with the developers.

The Quassel IRC Team can be contacted on **`Libera Chat/#quassel`**
(or **`#quassel.de`**).  If you have trouble getting Quassel to connect,
you can use [Libera Chat's web client](https://web.libera.chat/?channels=#quassel).

We always welcome new users in our channels!

You can learn more and reach out to us in several ways:
* [Visit our homepage][web-home]
* [Submit and browse issues on the bugtracker](https://bugs.quassel-irc.org)
  * GitHub issues are not used, but [pull requests](https://github.com/quassel/quassel/pull/new/master) are accepted!
* [Email the dev team - devel@quassel-irc.org][dev-email]

Thanks for reading,

~ *The Quassel IRC Team*

[web-home]: https://quassel-irc.org
[dev-email]: mailto:devel@quassel-irc.org
[repo-changelog]: ChangeLog
[ci-badge]: https://github.com/quassel/quassel/workflows/Quassel%20CI/badge.svg?branch=master
[ci-status-page]: https://github.com/quassel/quassel/actions?query=branch%3Amaster
