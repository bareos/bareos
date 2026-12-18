.. _InstallChapter:

Installing the Bareos Server
============================

.. index::
   pair: Bareos; Installation
   pair: Installation; Linux

This chapter explains how to get a Bareos server up and running. Later chapters cover configuration and operation in detail.

Bareos comes prepackaged for a number of Linux distributions. Additional information can be found in the chapter :ref:`Operating Systems <SupportedOSes>`.

On supported Linux distributions, the preferred way to install a single-host Bareos server is the :command:`bareos-setup` tool. Download the self-extracting :file:`bareos-setup.run` bundle manually, copy it to the target host, and execute it as an administrator. The tool detects the platform, configures the Bareos repository, installs the required packages, prepares the local catalog where required, creates an initial WebUI administrator, enables the required services, and verifies that they are active.

For custom, distributed, non-standard, or non-Linux installations, use the manual installation instructions below as the second option.

Preferred option: install with bareos-setup
-------------------------------------------

The :command:`bareos-setup` tool is intended for installing a Bareos server on a supported Linux distribution. It is available as a web based wizard and as a terminal UI (TUI).

The tool can configure either the Bareos Community or the Bareos Subscription
repository, whether the bundle was downloaded from the Community repository
or through the short URL. Subscription repositories require valid credentials.
For evaluation access, see https://www.bareos.com/try/.

The bundle automatically selects the executable for the host architecture:
x86-64 or ARM64. A bundle may contain only one of these architectures; it
reports an error if the executable for the host is not included.

The :file:`bareos-setup.run` bundle will be available from
https://bareos.com/setup, a short URL that redirects to the current bundle.
The bundle is signed; its detached signature,
:file:`bareos-setup.run.asc`, is available in the same directory.

.. admonition:: Alternative download location

   If the short URL is unavailable, try the :file:`bareos-setup/` directory
   in the `current Community repository <https://download.bareos.org/current/bareos-setup/>`_.
   Each Bareos repository has a top-level :file:`bareos-setup/` subdirectory:
   the bundle is available at ``<repository-root>/bareos-setup/bareos-setup.run``
   and its detached signature is alongside it as :file:`bareos-setup.run.asc`.

.. admonition:: Optional signature verification

   If desired, verify the signature before running the bundle using the matching
   public key published with the corresponding Bareos package repository.
   The key is available in that repository's directory as :file:`Release.key`
   for Debian-based distributions or :file:`repodata/repomd.xml.key` for
   RPM-based distributions; see :ref:`section-AddSoftwareRepository`.

   .. code-block:: shell-session
      :caption: Verify the setup bundle

      user@host:~$ gpg --import /path/to/Release.key
      user@host:~$ gpg --verify bareos-setup.run.asc bareos-setup.run

   For an RPM-based repository, use the path to
   :file:`repodata/repomd.xml.key` instead of :file:`Release.key`.

.. admonition:: Optional binary extraction

   Extracting the binaries is optional and is not required to run the bundle.
   To inspect or run an architecture-specific binary separately, extract the
   bundle without starting the installer using Makeself's ``--noexec`` option:

   .. code-block:: shell-session
      :caption: Extract the setup bundle without running the installer

      user@host:~$ sh bareos-setup.run --noexec --target bareos-setup-extracted

Run the bundle with :command:`sh`. When passing options to
:command:`bareos-setup`, put ``--`` between the bundle name and the options,
as shown below.

Web based installation
~~~~~~~~~~~~~~~~~~~~~~

Run the bundle on the target Linux host:

.. code-block:: shell-session
   :caption: Start the Bareos setup web wizard

   root@host:~# sh bareos-setup.run

By default, the setup service listens only on the local loopback interface and opens a browser automatically. On headless systems, use ``--no-browser`` and open the printed URL manually:

.. code-block:: shell-session
   :caption: Start the Bareos setup web wizard without opening a browser

   root@host:~# sh bareos-setup.run -- --no-browser
   Open this URL in your browser: http://127.0.0.1:19101/?token=...

The URL contains a setup token and should be treated as sensitive.

.. _section-bareos-setup-remote:

Accessing the wizard from another host
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

The setup service speaks plain HTTP, so it must not be exposed directly to an untrusted network. To run the wizard from your workstation, forward the setup port over SSH instead. This is the recommended way to install a remote server:

.. code-block:: shell-session
   :caption: Forward the setup port over SSH

   user@workstation:~$ ssh -L 19101:127.0.0.1:19101 root@server

Leave that session open, start the wizard in it, and open the printed ``http://127.0.0.1:19101/?token=...`` URL in your local browser:

.. code-block:: shell-session
   :caption: Start the wizard inside the forwarded session

   root@server:~# sh bareos-setup.run -- --no-browser

All traffic is then encrypted and authenticated by SSH, and the setup service still listens only on the server's loopback interface. Because the browser reaches the wizard through the tunnel, the connection is a local one from the server's point of view, so the wizard also accepts Bareos Subscription credentials directly in the browser.

Alternatively, the setup service can be bound to a reachable interface:

.. code-block:: shell-session
   :caption: Listen on all interfaces

   root@host:~# sh bareos-setup.run -- --listen 0.0.0.0 --no-browser

Use this only on a trusted network. The setup wizard executes privileged commands as root or through sudo, the setup token in the URL is the only access control, and the connection is not encrypted. For that reason the wizard does not accept Bareos Subscription credentials in the browser over such a connection; it asks for them on the terminal it is running on instead. Prefer the SSH tunnel above.

The web wizard guides you through these steps:

#. Detect the Linux distribution and package manager.
#. Choose the Bareos Community or Bareos Subscription repository.
#. Install the required Bareos, PostgreSQL, and WebUI packages.
#. Prepare the catalog where required.
#. Create an initial WebUI administrator account.
#. Enable the WebUI proxy and web server.
#. Verify that the required services are active.

When the installation is complete, the wizard shows the WebUI URLs, the initial WebUI administrator credentials, and next steps. You can also manage the Bareos system locally with :command:`bconsole`.

TUI installation
~~~~~~~~~~~~~~~~

If no browser is available, run the same setup flow in terminal UI mode:

.. code-block:: shell-session
   :caption: Start the Bareos setup terminal UI

   root@host:~# sh bareos-setup.run -- --tui

The TUI asks whether to use the Bareos Community or Bareos Subscription repository. When using the subscription repository, enter your subscription credentials when prompted. The credentials are passed to :command:`curl` through standard input configuration and are not placed on the command line.

At the end of a successful TUI installation, the generated WebUI administrator password is printed in the terminal. Store it safely.

Unattended installation
~~~~~~~~~~~~~~~~~~~~~~~

Use ``--unattended`` to install a complete Linux server without starting a
browser, HTTP listener, or terminal prompts:

.. code-block:: shell-session

   root@host:~# sh bareos-setup.run -- --unattended

Without a repository override, setup selects the Community repository for the
detected distribution and executes its repository helper unchanged, using the
helper's embedded ``URL`` assignment. Unsupported distributions require an
explicit override instead of an interactive repository selection.

For a CI staging repository, pass an explicit override:

.. code-block:: shell-session

   root@host:~# sh bareos-setup.run -- --unattended \
       --override-repo-url https://ci.example/packages/build/Debian_12

The override URL must include the distribution directory containing
``add_bareos_repositories.sh``. The downloaded helper's ``URL`` assignment is
replaced with the supplied URL, so packages are installed from the CI build
instead of the public repository. Only use trusted repositories: their helpers
are executed as root. Repository URLs must use HTTPS, and redirects to other
protocols are rejected. Credentials in URLs, query parameters, and multiple
repositories are not supported. With an explicit override, helpers without a
``URL`` assignment fail explicitly. Without an override, no ``URL`` assignment
is required or rewritten.

This mode uses the same installation steps as the TUI: package installation,
local PostgreSQL and catalog initialization, base configuration, service
enablement/startup, and active-service checks. It requires a fresh server and
does not upgrade an existing installation or overwrite setup-owned configuration.
An existing local PostgreSQL cluster is reused. Where ``postgresql-setup``
is required, the installer checks the service's ``PGDATA`` directory and
initializes it only if it is missing or empty. A nonempty directory without
a nonempty ``PG_VERSION`` file is rejected without removing existing data.
The generated WebUI administrator password is not printed in CI logs; it is
stored in :file:`/etc/bareos/bareos-dir.d/console/admin.conf`.

Use ``--extra-package PACKAGE`` for additional test packages,
``--without-webui`` for a server without the WebUI, and ``--dry`` to preview
commands without changing the host.

Terminal and unattended modes display Boris the wizard once at startup,
including dry runs and redirected output. The banner uses UTF-8 line art when
the first nonempty locale setting among ``LC_ALL``, ``LC_CTYPE``, and ``LANG``
specifies UTF-8; otherwise it uses plain ASCII. A terminal font with the
appropriate glyphs is needed to display the UTF-8 version correctly.
Browser mode, ``--help``, and ``--version`` do not display the terminal artwork.

Tape support and additional repositories
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Tape support is enabled by default. Use ``--without-tape-support`` to omit
``bareos-storage-tape`` from the automatic package selection while retaining
disk storage and the rest of the server. This does not remove tape packages
already installed or prevent explicitly requesting them with ``--extra-package``.
The terminal wizard offers a tape-support prompt; the web wizard has a
corresponding checkbox.

Enabling tape does not authorize adding third-party or vendor repositories.
Use ``--allow-tape-repositories`` (or the separate terminal/web permission) to
allow approved vendor repositories when dependencies are missing. This option
cannot be combined with ``--without-tape-support``. No repositories are enabled
when the required packages are already installed or available.

Automatic repository activation is currently limited to:

* RHEL 9 and 10 on x86_64/aarch64: enable the official BaseOS and AppStream
  repositories through ``subscription-manager``. A valid entitlement is
  required. Dependency queries require the package manager's ``repoquery``
  support, provided by ``dnf-plugins-core`` when it is not already available.
* Registered SLES/SLED 15.6 and 15.7 on x86_64/aarch64: enable
  ``PackageHub/<version>/<architecture>`` using ``SUSEConnect``.

The installer refreshes metadata and checks dependencies again after activation.
Registration, metadata, signing, or repository-activation errors stop installation.
Other platforms require manually configured repositories when dependencies
are unavailable; the installer does not mix packages from unrelated distributions.
Without repository consent, the existing SUSE missing-``mtx`` warning and
tape-omission behavior is retained.

Unregistered Red Hat UBI repositories may omit ``mt-st`` and ``mtx``.
Adding EPEL alone is not a solution for these dependencies. Use
``--without-tape-support`` on such systems, or configure an entitled RHEL
environment. Repository consent does not register or purchase an entitlement.

.. _section-bareos-setup-unknown-distribution:

Unsupported distributions
~~~~~~~~~~~~~~~~~~~~~~~~~

Bareos publishes repositories for a fixed set of distributions. If
:command:`bareos-setup` cannot identify or automatically support the running
distribution, for example on a derivative, a rebuild, or openSUSE Tumbleweed,
it does not abort. Instead it offers a manual choice of the repository to
install from, in both the web wizard and the TUI. A distribution that declares
a compatible family through ``ID_LIKE`` in :file:`/etc/os-release` is used to
preselect a matching suggestion.

.. warning::

   Installing a Bareos repository that was built for a different distribution is neither tested nor supported. Only do this if you know that the selected repository is binary compatible with the running system.

A manual choice is offered when the distribution is not automatically
supported. It is not possible to override the repository on a distribution
that :command:`bareos-setup` supports automatically, because that could only
produce a mismatched installation.

The package manager cannot be chosen manually. If none of :command:`apt`, :command:`dnf`, :command:`yum` or :command:`zypper` is present, :command:`bareos-setup` cannot install Bareos on that system and reports this instead of continuing.

Second option: manual installation
----------------------------------

Manual installation remains useful for non-Linux systems, distributed installations, and deployments that need custom package selection or custom database handling.

If Bareos is available as a package, the manual installation requires these steps to get to a running Bareos system:

#.

   :ref:`section-AddSoftwareRepository`

#.

   :ref:`section-InstallBareosPackages`

#.

   :ref:`section-CreateDatabase`

#.

   :ref:`section-StartDaemons`

This will start a very basic Bareos installation which will regularly backup a directory to disk. In order to fit it to your needs, you’ll have to adapt the configuration and might want to backup other clients.

.. _section-AddSoftwareRepository:

Decide about the Bareos release to use
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

There are different types of Bareos repositories:

1. Bareos Subscription repositories on https://download.bareos.com/

   * Contain the repositories for the Bareos Subscription customers.
   * The last three major releases are maintained, https://download.bareos.com/bareos/release/
   * Older versions stay available.
   * While the repository can be browsed, using them do require authentication credentials, which come with a Bareos subscription.

.. note::

   Interested in the subscription repositories? Start with a Bareos Evaluation Subscription at
   https://www.bareos.com/try/ .

2. Bareos Community repositories on https://download.bareos.org/ with

   * latest build of the most recent Bareos stable branch at https://download.bareos.org/current/
   * latest build of the Bareos master branch at https://download.bareos.org/next/

For details, see :ref:`section-BareosBinaryReleasePolicy`.

The public key to verify a repository is also in repository directory (:file:`Release.key` for Debian based distributions, :file:`repodata/repomd.xml.key` for RPM based distributions).

The following code snippets are shell scripts that can be used as orientation how to download the package repositories and install Bareos packages. The release version number for **bareos** and the corresponding Linux distribution have to be updated for your needs, respectively.

To simplify the installation, all Linux and FreeBSD repositories on https://download.bareos.org/ and https://download.bareos.com/ contain a script named :file:`add_bareos_repositories.sh`.

Download the :file:`add_bareos_repositories.sh` script
matching the requested Bareos release
and the distribution of the target system.
Copy the script onto the target system and
execute it with a shell (:command:`sh`) as root (e.g. using :command:`sudo`)
or manually perform the steps that are documented in the script.

For example the script URL Debian 13 of the community current repository is:

* https://download.bareos.org/current/Debian_13/add_bareos_repositories.sh


For Bareos Subscription customers the URL of the bareos-25 release for Debian 13 is:

* https://download.bareos.com/bareos/release/25/Debian_13/add_bareos_repositories.sh


.. note::

   Bareos Subscription customers have credentials to authenticate against https://download.bareos.com.
   Some files can be accessed without authentication, but to use the repositories,
   authentication is mandatory. When downloading the file :file:`add_bareos_repositories.sh`,
   it is ready to use, because it contains your personal authentication credentials.
   Therefore downloading this file requires authentication.
   If this is inconvenient, you can alternatively download :file:`add_bareos_repository_template.sh`
   and set ``BAREOS_USERNAME`` and ``BAREOS_PASSWORD`` manually.



.. _section-InstallBareosPackages:

Install the Bareos Software Packages
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The |dir| requires a PostgreSQL database as its catalog.
The Bareos database packages have their dependencies only to the database client packages,
therefore the database itself must be installed manually.

.. important::

   Install and start a |postgresql| database server.


The package **bareos** is only a meta package which contains dependencies on the main components of Bareos, see :ref:`section-BareosPackages`. If you want to setup a distributed environment (like one Bareos Director, separate database server, multiple Bareos Storage Daemons) you have to choose the regarding Bareos packages to install on each of the hosts instead of just installing the **bareos** package.


.. _section-InstallBareosPackagesRedhat:

Install on RedHat based Linux Distributions
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

RHEL and derivatives, Fedora
''''''''''''''''''''''''''''

.. index::
   single: Platform; RHEL
   single: Platform; CentOS
   single: Platform; Fedora
   single: Platform; EL

The RHEL_* repository is for Red Hat Enterprise Linux,
the EL_* repositories are for RHEL derivatives,
like AlmaLinux, CentOS Stream, Oracle and Rocky Linux.
These repositories are automatically tested against several of this distributions.

Download the matching :file:`add_bareos_repositories.sh` script from
https://download.bareos.com/bareos/release/,
https://download.bareos.org/current/ or https://download.bareos.org/next/,
copy it to the target system and execute it:

.. code-block:: shell-session
   :caption: Shell example script for Bareos installation on Fedora, RHEL and RHEL derivatives (EL)

   root@host:~# sh ./add_bareos_repositories.sh
   root@host:~# yum install bareos

If authentication credentials are required (https://download.bareos.com)
they are stored within the repo file :file:`/etc/yum.repos.d/bareos.repo`.


.. _section-InstallBareosPackagesSuse:

Install on SUSE based Linux Distributions
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

SUSE Linux Enterprise Server (SLES), openSUSE
'''''''''''''''''''''''''''''''''''''''''''''

.. index::
   single: Platform; SLES
   single: Platform; openSUSE

Download the matching :file:`add_bareos_repositories.sh` script from
https://download.bareos.com/bareos/release/,
https://download.bareos.org/current/ or https://download.bareos.org/next/,
copy it to the target system and execute it:

.. code-block:: shell-session
   :caption: Shell example script for Bareos installation on SLES / openSUSE

   root@host:~# sh ./add_bareos_repositories.sh
   root@host:~# zypper install bareos

If authentication credentials are required (https://download.bareos.com)
they are stored in the file :file:`/etc/zypp/credentials.d/bareos`.


.. _section-InstallBareosPackagesDebian:

.. _install-on-Univention-Corporate-Server:

.. _section-univentioncorporateserver:

Install on Debian based Linux Distributions
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Debian / Ubuntu / Univention Corporate Server (UCS)
'''''''''''''''''''''''''''''''''''''''''''''''''''

.. index::
   single: Platform; Debian
   single: Platform; Ubuntu
   single: Platform; Univention Corporate Server

Download the matching :file:`add_bareos_repositories.sh` script from
https://download.bareos.com/bareos/release/,
https://download.bareos.org/current/ or https://download.bareos.org/next/,
copy it to the target system and execute it:

.. code-block:: shell-session
   :caption: Shell example script for Bareos installation on Debian / Ubuntu / UCS

   root@host:~# sh ./add_bareos_repositories.sh
   root@host:~# apt update
   root@host:~# apt install bareos

The :file:`add_bareos_repositories.sh` script will:

* Create a Bareos signature key file :file:`/etc/apt/keyrings/bareos-*.gpg`.
* Create the Bareos repository configuration file :file:`/etc/apt/sources.list.d/bareos.sources`

   * This file refers to the Bareos repository on the download server and to the local :file:`/etc/apt/keyrings/bareos-*.gpg` file.

* If authentication credentials are required (https://download.bareos.com)
  they are stored in the file :file:`/etc/apt/auth.conf.d/download_bareos_com.conf`.

Univention Corporate Server
"""""""""""""""""""""""""""

.. index::
   single: Platform; Univention Corporate Server

The `Univention Corporate Server (UCS) <https://www.univention.de/>`_ is an enterprise Linux distribution based on Debian.

Earlier releases (Bareos < 21, UCS < 5.0) offered extended integration into UCS and provided its software also via the Univention App Center.
With version 5.0 of the UCS App Center the method of integration changed requiring commercially not reasonable efforts for deep integration.

Bareos continues to support UCS with the same functionality as the other Linux distributions.

During the build process, Bareos Debian 10 packages are automatically tested on an UCS 5.0 system.
Only packages that passes this acceptance test, will get released by the Bareos project.

.. note::

   While Bareos offers a software repository for UCS >= 5,
   this repository is identical with the corresponding Debian repository.
   The included APT sources file will also refer to the Debian repository.



.. _section-FreeBSD:

.. _section-InstallBareosPackagesFreebsd:

Install on FreeBSD based Distributions
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

.. index::
   single: Platform; FreeBSD

Download the matching :file:`add_bareos_repositories.sh` script from
https://download.bareos.com/bareos/release/,
https://download.bareos.org/current/ or https://download.bareos.org/next/,
copy it to the target system and execute it:

.. code-block:: shell-session
   :caption: Shell example script for Bareos installation on FreeBSD

   root@host:~# sh ./add_bareos_repositories.sh

   ## install Bareos packages
   root@host:~# pkg install --yes bareos.com-director bareos.com-storage bareos.com-filedaemon bareos.com-database-postgresql bareos.com-bconsole


The :file:`add_bareos_repositories.sh` script will:

* Create the Bareos repository configuration file :file:`/usr/local/etc/pkg/repos/bareos.conf`.
* If authentication credentials are required (https://download.bareos.com)
  they are stored inside the Bareos repository configuration file.


.. _section-CreateDatabase:

Prepare Bareos database
~~~~~~~~~~~~~~~~~~~~~~~

We assume that you already have your PostgreSQL database server installed and basically running.

For details, see chapter :ref:`CatMaintenanceChapter`.

Debian based Linux Distributions
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Since Bareos :sinceVersion:`14.2.0: dbconfig-common (Debian)` the Debian (and Ubuntu) based packages support the **dbconfig-common** mechanism to create and update the Bareos database.

Follow the instructions during install to configure it according to your needs.

.. image:: /include/images/dbconfig-1-enable.*

If you decide not to use **dbconfig-common** (selecting :strong:`<No>` on the initial dialog), follow the instructions for :ref:`section-CreateDatabaseOtherDistributions`.

For details see :ref:`section-dbconfig`.


.. _section-CreateDatabaseOtherDistributions:

Other Platforms
^^^^^^^^^^^^^^^

If your PostgreSQL administration user is **postgres** (default), use the following commands:

Linux
'''''

.. code-block:: shell-session
   :caption: Setup Bareos catalog with PostgreSQL (Linux)

   su postgres -c /usr/lib/bareos/scripts/create_bareos_database
   su postgres -c /usr/lib/bareos/scripts/make_bareos_tables
   su postgres -c /usr/lib/bareos/scripts/grant_bareos_privileges

FreeBSD
'''''''

.. code-block:: shell-session
   :caption: Setup Bareos catalog with PostgreSQL (FreeBSD)

   su postgres -c /usr/local/lib/bareos/scripts/create_bareos_database
   su postgres -c /usr/local/lib/bareos/scripts/make_bareos_tables
   su postgres -c /usr/local/lib/bareos/scripts/grant_bareos_privileges


.. _section-StartDaemons:

Start the daemons
~~~~~~~~~~~~~~~~~

Please remark, the Bareos Daemons need to have access to the TCP ports 9101-9103.

Linux
^^^^^

Depending on the Linux distribution,
the name of the Bareos services either correspond to the
package names (Debian and derivatives)
or to the binary names (e.g. RPM based distributions).

To enable and start the daemon,
either use

.. code-block:: shell-session
   :caption: Enable and start the Bareos Daemons (Debian/Ubuntu/UCS)

   root@host:~# systemctl enable --now bareos-director.service
   root@host:~# systemctl enable --now bareos-storage.service
   root@host:~# systemctl enable --now bareos-filedaemon.service

or

.. code-block:: shell-session
   :caption: Enable and start the Bareos Daemons (RPM based distributions)

   root@host:~# systemctl enable --now bareos-dir.service
   root@host:~# systemctl enable --now bareos-sd.service
   root@host:~# systemctl enable --now bareos-fd.service


FreeBSD
^^^^^^^

.. code-block:: shell-session
   :caption: Configure Bareos on FreeBSD

   ## enable services
   root@host:~# sysrc bareosdir_enable=YES
   root@host:~# sysrc bareossd_enable=YES
   root@host:~# sysrc bareosfd_enable=YES

   ## start services
   root@host:~# service bareos-dir start
   root@host:~# service bareos-sd start
   root@host:~# service bareos-fd start



Now you should be able to log in to the |dir| using the :ref:`section-bconsole`.

When you want to use the |webui|, please refer to the chapter :ref:`section-install-webui`.
