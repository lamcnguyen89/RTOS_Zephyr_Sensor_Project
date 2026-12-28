package com.example.esp32_sensor_android_app

import android.annotation.SuppressLint
import android.net.Uri
import android.webkit.WebChromeClient
import android.webkit.WebMessage
import android.webkit.WebMessagePort
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebView
import android.webkit.WebViewClient
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.viewinterop.AndroidView
import org.json.JSONObject
import java.io.ByteArrayInputStream

// A local origin for APK assets. DashboardClient supplies their contents to the WebView.
private val dashboardOrigin = Uri.parse("https://esp32-dashboard.invalid")
private val dashboardAssets = mapOf(
    "/" to ("index.html" to "text/html"),
    "/dashboard.css" to ("dashboard.css" to "text/css"),
    "/dashboard.js" to ("dashboard.js" to "text/javascript"),
    "/pixelify-sans.woff2" to ("pixelify-sans.woff2" to "font/woff2"),
    "/favicon.ico" to ("favicon.ico" to "image/x-icon")
)

private fun Uri.isDashboardOrigin() =
    scheme == dashboardOrigin.scheme && encodedAuthority == dashboardOrigin.encodedAuthority

/** Embeds the browser dashboard used by the ESP32's Wi-Fi hotspot. */
@SuppressLint("SetJavaScriptEnabled")
@Composable
internal fun BluetoothDashboard(bluetooth: WeatherBluetooth, modifier: Modifier = Modifier) {
    AndroidView(
        modifier = modifier,
        factory = { context ->
            WebView(context).apply {
                settings.javaScriptEnabled = true
                settings.allowFileAccess = false
                settings.allowContentAccess = false
                webChromeClient = WebChromeClient()
                val client = DashboardClient(bluetooth)
                tag = client
                webViewClient = client
                loadUrl("$dashboardOrigin/")
            }
        },
        onRelease = { view ->
            // The bridge belongs to this WebView. The connection belongs to the ViewModel.
            (view.tag as DashboardClient).close()
            view.destroy()
        }
    )
}

private class DashboardClient(private val bluetooth: WeatherBluetooth) : WebViewClient() {
    private var dashboardPort: WebMessagePort? = null

    override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest): Boolean =
        !request.isForMainFrame || !request.url.isDashboardOrigin() || request.url.path != "/"

    // Serve only the packaged files from the local dashboard origin.
    override fun shouldInterceptRequest(view: WebView, request: WebResourceRequest): WebResourceResponse {
        val asset = dashboardAssets[request.url.path]
        if (request.method != "GET" || !request.url.isDashboardOrigin() || asset == null) {
            return WebResourceResponse("text/plain", "UTF-8", 403, "Forbidden", emptyMap(),
                ByteArrayInputStream(ByteArray(0)))
        }
        val headers = mapOf(
            "Content-Security-Policy" to "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self'; font-src 'self'; base-uri 'none'; form-action 'none'",
            "X-Content-Type-Options" to "nosniff"
        )
        return WebResourceResponse(asset.second, "UTF-8", 200, "OK", headers, view.context.assets.open(asset.first))
    }

    // Keep one end of the channel in Kotlin and give the trusted page the other end.
    override fun onPageFinished(view: WebView, url: String) {
        val uri = Uri.parse(url)
        if (dashboardPort != null || !uri.isDashboardOrigin() || uri.path != "/") return
        val ports = view.createWebMessageChannel()
        dashboardPort = ports[0]
        ports[0].setWebMessageCallback(object : WebMessagePort.WebMessageCallback() {
            override fun onMessage(port: WebMessagePort, message: WebMessage) {
                val data = message.data ?: return
                bluetooth.requestDashboard(data) { response, error ->
                    // A reply may arrive after this WebView has been destroyed or replaced.
                    if (dashboardPort === port) {
                        val result = JSONObject()
                        if (response != null) result.put("response", response)
                        else result.put("error", error ?: "Dashboard request failed.")
                        port.postMessage(WebMessage(result.toString()))
                    }
                }
            }
        })
        view.postWebMessage(WebMessage("esp32-dashboard", arrayOf(ports[1])), dashboardOrigin)
    }

    fun close() {
        dashboardPort?.close()
        dashboardPort = null
    }
}
