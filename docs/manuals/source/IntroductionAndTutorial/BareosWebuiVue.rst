.. _section-webui:
.. _section-webui-vue:

Bareos WebUI Vue
================

.. index::
   single: WebUI Vue
   single: WebUI; Vue

The Vue-based Bareos WebUI is a new single-page application located in
:file:`webui-vue/`.
It was introduced as a technical preview in Bareos 25.1.
Starting with Bareos 26, it is the default interface selected by the
:file:`bareos-webui` package name.

.. note::

   The default Apache configuration shipped with the Vue WebUI redirects
   :file:`/` and the former :file:`/bareos-webui-new/` URL to
   :file:`/bareos/`.

The Vue WebUI uses the same Bareos Director console concepts as the classic
WebUI, so user access still depends on properly configured
:config:option:`Dir/Console` resources and matching ACLs.

Architecture overview
---------------------

The Vue WebUI consists of:

* the static SPA bundle installed below :file:`/usr/share/bareos-webui-vue`
* an Apache configuration that exposes the bundle below
  :file:`/bareos/`
* the :command:`bareos-webui-proxy` service, which accepts both HTTP session
  requests and WebSocket connections and forwards them to the Bareos Director

The default Apache configuration proxies both :file:`/bareos/ws` and
:file:`/bareos/api/` to :command:`bareos-webui-proxy` on port **9104**.
The HTTP endpoints are used for session login, restore, and logout, while the
WebSocket endpoint is used for the interactive director connection.

By default, :command:`bareos-webui-proxy` starts without an explicit config
file. If :file:`/etc/bareos-webui-proxy/bareos-webui-proxy.ini` exists, it is
loaded. Otherwise built-in defaults are used.
The package ships a default template
:file:`bareos-webui-proxy.ini` in the Bareos config template directory
(for example :file:`/usr/lib/bareos/defaultconfigs/`), so administrators can
copy and adapt it into :file:`/etc/bareos-webui-proxy/` when needed.
When ``--config`` is used explicitly, the given file must exist.
Every configuration file, with or without PAM settings, must meet the
:ref:`webui-proxy-config-permissions` requirements. Missing implicit configuration
still uses built-in defaults.

.. _section-install-webui:

Installation and access
-----------------------

The WebUI is installed via the :file:`bareos-webui-vue` package and uses
the Apache configuration file :file:`bareos-webui-vue.conf`. Installing
:file:`bareos-webui` selects the Vue WebUI.

After installation, open the WebUI at:

.. code-block:: text

   https://HOSTNAME/bareos/

To use it successfully, ensure that:

* the Vue WebUI bundle is installed
* the Apache configuration for :file:`/bareos/` is enabled
* :command:`bareos-webui-proxy` is installed and running
* the HTTP and WebSocket proxy targets on port **9104** are reachable from
  Apache
* suitable Bareos Director console credentials exist

The Vue package includes example Director console and limited profile
resources in :file:`/usr/lib/bareos/defaultconfigs/bareos-dir.d/`.
To use the console example, copy it to
:file:`/etc/bareos/bareos-dir.d/console/admin.conf` without overwriting an
existing resource, replace the password placeholder with a unique, strong
password, and reload the Director.
The example uses the Director's default TLS-PSK settings.

.. _section-webui-vue-nginx:

Using nginx instead of Apache
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

The packages configure Apache only. Example files for nginx are installed in
the :file:`nginx/` subdirectory of the documentation directory of the
:file:`bareos-webui-vue` package:

* :file:`bareos-webui-vue.conf`: the locations needed by the WebUI
* :file:`nginx.conf` and :file:`bareos-webui-nginx.service`: a dedicated nginx
  instance for the WebUI

The locations are:

.. literalinclude:: ../../../../webui-vue/install/nginx/bareos-webui-vue.conf
   :language: nginx

To add the WebUI to an existing nginx site, copy
:file:`bareos-webui-vue.conf` to the nginx configuration and include it in the
``server`` block. Then check the configuration with ``nginx -t`` and reload
nginx.

To run a dedicated instance instead, copy both configuration files to
:file:`/etc/bareos-webui-nginx/` and the unit to :file:`/etc/systemd/system/`,
then start it:

.. code-block:: shell-session

   systemctl daemon-reload
   systemctl enable --now bareos-webui-nginx

It listens on ``127.0.0.1:9105`` without TLS. For access from other hosts, put
a TLS reverse proxy in front of it and set ``X-Forwarded-Proto`` as described
in the example.

.. _WebuiSubscription:

Subscriptions
-------------

To view the Backup Unit Report, open **Director > Subscription** in the
WebUI. The report can be downloaded as JSON or PDF, with anonymized options
available to omit client names.

HTTPS configuration
-------------------

Use HTTPS to protect console credentials and other WebUI traffic.
Configure a trusted certificate and enforce HTTPS at the web server or
reverse proxy; HTTP is not automatically disabled or redirected.

For Apache, enable ``mod_headers`` so the packaged ``X-Forwarded-Proto``
directive takes effect and the proxy can mark HTTPS session cookies
``Secure``.

SELinux and AppArmor
--------------------

If Apache cannot reach the proxy, check SELinux/AppArmor audit logs and
adjust the relevant policy. On SELinux, check
``httpd_can_network_connect``. Do not disable either security system.

Upgrading from Bareos 25
------------------------

For package migration and upgrade instructions, see
:ref:`section-WebuiMigration26`.

Upgrading existing installations
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. warning::

   Configuration access rights are now enforced for every existing proxy
   configuration, including configurations without PAM settings. Previously
   accepted modes such as ``0644`` for the INI file or ``0775`` for its
   containing directory prevent the upgraded proxy from starting, making the
   Vue WebUI unavailable.

The updated parser rejects unquoted values containing a double quote and
quoted values containing unescaped interior double quotes. Before upgrading,
quote affected unquoted values, escaping each existing backslash as ``\\``
and each double quote as ``\"``. For example, change:

.. code-block:: ini

   director_name = dir\west"prod # site

to:

.. code-block:: ini

   director_name = "dir\\west\"prod" # site

For an already quoted value, escape any unescaped interior double quotes
without changing existing escape sequences. For example, change
``director_name = "dir"west"`` to ``director_name = "dir\"west"``.
These changes preserve the configured values and trailing comments.

Before upgrading an installation with an active configuration file, check the
proxy service account and apply the ownership and ``0640``/``0755`` permissions
described in :ref:`webui-proxy-config-permissions`. Apply this to
:file:`/etc/bareos-webui-proxy/bareos-webui-proxy.ini`, or the file selected by
``--config``, and its immediate containing directory. Preserve the existing
configuration values, applying only the quoting changes described above.
Replacing the file with the shipped template is not required.

If the upgrade has already completed, correct the access rights before
restarting :command:`bareos-webui-proxy`. Use the journal troubleshooting
commands in :ref:`webui-proxy-config-permissions` if startup fails.
Installations without an active implicit configuration file are unaffected
and continue to use built-in defaults.

Configuring multiple directors
------------------------------

By default, :command:`bareos-webui-proxy` connects to a single local Director.
To make multiple Directors selectable in the WebUI, copy the shipped config
template into place and add one section per Director:

.. code-block:: shell-session

   cp /usr/lib/bareos/defaultconfigs/bareos-webui-proxy.ini \
      /etc/bareos-webui-proxy/bareos-webui-proxy.ini

Set ownership and permissions as described in
:ref:`webui-proxy-config-permissions` before starting the proxy.

Then edit :file:`/etc/bareos-webui-proxy/bareos-webui-proxy.ini`:

.. code-block:: ini

   [listen]
   address = localhost
   port = 9104

   [bareos-dir]
   address = localhost

   [site-b]
   address = dr.example.com
   director_name = bareos-dir

Each section name (e.g. ``bareos-dir``, ``site-b``) is shown as a selectable
Director in the WebUI login and scope menu.
For available options, including ``director_name``, see
:ref:`Director section options <webui-vue-director-options>`.

After changing the config, restart the proxy:

.. code-block:: shell-session

   systemctl restart bareos-webui-proxy

Once logged in to multiple Directors, the scope menu at the top of the page
allows switching between them or viewing data from all Directors at once.

``[listen]`` section options
~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. list-table::
   :widths: 35 15 50
   :header-rows: 1

   * - Option
     - Default
     - Description
   * - ``address``
     - ``localhost``
     - Address the proxy binds to.
   * - ``port``
     - ``9104``
     - Port the proxy listens on.
   * - ``log_level``
     - ``info``
     - Minimum log level: ``debug``, ``info``, ``warn``, ``error``.
       The ``--log-level`` CLI flag takes precedence if specified.
   * - ``session_idle_timeout_minutes``
     - ``30``
     - Minutes of inactivity before a session is invalidated.
   * - ``session_absolute_lifetime_hours``
     - ``8``
     - Maximum session lifetime in hours regardless of activity.
   * - ``max_unauthenticated_connections``
     - ``100``
     - Maximum concurrent connections that have not yet completed login.

.. _webui-vue-director-options:

``[<director>]`` section options
~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~

.. list-table::
   :widths: 35 15 50
   :header-rows: 1

   * - Option
     - Default
     - Description
   * - ``address``
     - ``localhost``
     - Hostname or IP address of the Bareos Director.
   * - ``port``
     - ``9101``
     - Port the Bareos Director listens on.
   * - ``director_name``
     - *(section name)*
     - Real Director name as announced in the greeting banner.
       Set this when the section name differs from the Director name.
   * - ``tls_psk_disable``
     - ``no``
     - Set to ``yes`` to disable TLS-PSK for this Director connection.
       Not allowed with PAM Console settings.
   * - ``pam_console_name``
     - *(unset)*
     - Name of the Director Console resource used for PAM authentication.
       Set together with ``pam_console_password``.
   * - ``pam_console_password``
     - *(unset)*
     - Shared password of the PAM Console resource, stored only on the proxy.
       Users enter their individual PAM passwords, not this secret.

.. _webui-proxy-pam:

PAM login
---------

Users log in through the normal Vue username/password form using their
individual PAM credentials. Administrators configure the shared Console
credentials on the proxy, so users never need to know or submit them.

On the Director, configure a PAM-enabled Console and a User resource for each
permitted PAM user:

.. code-block:: bareosconfig

   Console {
     Name = "PamConsole"
     Password = "<shared-console-secret>"
     UsePamAuthentication = yes
   }

   User {
     Name = "alice"
     Profile = "webui-admin"
   }

Choose a Profile appropriate for that user's permissions. Configure the
``bareos`` PAM service on the Director host, including authentication and
account rules, as described in :doc:`/TasksAndConcepts/PAM`.

On the proxy, add both Console settings to the corresponding Director section:

.. code-block:: ini

   [listen]
   address = localhost
   port = 9104

   [production]
   address = director.example.org
   director_name = bareos-dir
   tls_psk_disable = no
   pam_console_name = PamConsole
   pam_console_password = "<shared-console-secret>"

The Console name/password must match the Director resource. In configuration
values, ``#`` and ``;`` start comments unless the value is enclosed in double
quotes. In quoted values, escape a literal double quote as ``\"`` and a
backslash as ``\\``; other escapes are invalid. Only whitespace or a comment
may follow the closing quote. In unquoted values, double quotes are invalid and
backslashes are literal and do not escape comment markers. Section names have
no quoting syntax, so ``#`` and ``;`` also start comments there.
Both settings must be nonempty; an incomplete pair or disabled TLS-PSK prevents
proxy startup. A Console without ``UsePamAuthentication = yes`` cannot be used
for this login mode.

Select ``production`` in the Vue login form, then enter ``alice`` and Alice's
PAM password. The Director authenticates Alice and applies her User/Profile
permissions. Interactive PAM prompts and MFA conversations are not supported.
Directors without the PAM settings continue to use Console name/password
login. Reconnects use the user's credentials retained in proxy session memory;
logout or session expiry removes them.

.. _webui-proxy-config-permissions:

Configuration file access rights
--------------------------------

Restrict the INI file to administrators and the proxy service account
(mode ``0640`` or stricter, with the proxy's effective service group).
The containing directory may have mode ``0755`` or stricter: group and other
users may list and traverse it, but must not have write access. Its group does
not need to match the service group. Both file and directory must be owned by
root or the proxy's effective user. The file must have no other-user access
or group write access. Executable configuration files and special mode bits
on either the file or directory are rejected. If file group access is enabled,
the group must match the proxy's effective group.
These checks are enforced before parsing every configuration
file, even without PAM settings; unsafe permissions prevent startup.
Starting without an implicit configuration file still uses built-in defaults.

For the usual ``bareos`` service group:

.. code-block:: shell-session

   chown root:bareos /etc/bareos-webui-proxy
   chmod 0755 /etc/bareos-webui-proxy
   chown root:bareos /etc/bareos-webui-proxy/bareos-webui-proxy.ini
   chmod 0640 /etc/bareos-webui-proxy/bareos-webui-proxy.ini

Check the installed service's account before choosing ownership:

.. code-block:: shell-session

   systemctl show bareos-webui-proxy -p User -p Group

The proxy exits with a fatal error for unsafe configuration access rights. The message
identifies the file or directory, its current octal mode and numeric owner/group,
the failed requirement, and the recommended ``chmod 0640`` or ``chmod 0755``
fix. Ownership/group errors also report the permitted service UID/GID.
For example, a world-readable INI produces an ``unsafe configuration file``
error with ``mode 0644`` and ``chmod 0640``. A group- or world-writable directory
produces ``unsafe configuration directory`` and ``chmod 0755``.
Neither message includes the Console password.

If the service cannot open the file or directory at all, the error instead
reports the affected path and operating-system reason, with a reminder to
check the service's read/search permissions. Inspect service errors with:

.. code-block:: shell-session

   journalctl -u bareos-webui-proxy -n 50 --no-pager

Configuration files and their immediate containing directory must not be
symbolic links. The loader checks permissions on the opened file and directory,
not a separate filename lookup. Non-PAM files have the same requirements.
Do not place the file in the SPA's static directory.
Restart :command:`bareos-webui-proxy` after
editing it. Use HTTPS between the browser and web server as well as TLS-PSK
between the proxy and Director.

What is already available
-------------------------

The Vue WebUI covers important day-to-day workflows, including:

* login with Bareos console credentials
* PAM login with server-configured Console credentials
* dashboard views
* job overview and job details
* restore workflows, including plugin restore options
* client, fileset, schedule, storage, and volume views
* Director status and message views
* a console popup for command execution
* multi-director capable views where supported by the page

Known differences and current limitations
-----------------------------------------

Important limitations are:

* documentation and operational guidance are still catching up
* some workflows are intentionally presented differently than in the classic
  WebUI instead of being a 1:1 port
* the Vue WebUI depends on :command:`bareos-webui-proxy`, which is a separate
  runtime component

Further information
-------------------

For developer-oriented details, see :ref:`section-dev-webui-vue`.
