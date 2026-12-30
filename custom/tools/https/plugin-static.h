/* Modules of the static lighttpd: TLS and the proxy to busybox httpd. indexfile, dirlisting and staticfile
 * are added to server.modules by lighttpd itself, it does not start without them. */
PLUGIN_INIT(mod_mbedtls)
PLUGIN_INIT(mod_proxy)
PLUGIN_INIT(mod_indexfile)
PLUGIN_INIT(mod_dirlisting)
PLUGIN_INIT(mod_staticfile)
