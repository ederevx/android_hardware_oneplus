/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
package org.lineageos.opcamera.test;

import android.app.Activity;
import android.os.Bundle;
import android.os.Process;
import android.util.Log;
import android.view.ViewGroup;
import android.widget.TextView;

import org.lineageos.opcamera.client.ProcessorConnection;

public final class ProbeActivity extends Activity {
    private static final String TAG = "OpCameraTestClient";

    private ProcessorConnection connection;
    private TextView statusView;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        statusView = new TextView(this);
        setContentView(statusView, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        Log.i(TAG, "package=" + getPackageName()
                + " pid=" + Process.myPid()
                + " uid=" + Process.myUid()
                + " is64Bit=" + Process.is64Bit());
        show("binding...");
        connection = new ProcessorConnection(this, getMainExecutor());
        connection.probe(new ProcessorConnection.Callback() {
            @Override
            public void onResult(int apiVersion, int loaderStatus) {
                Log.i(TAG, "bind accepted apiVersion=" + apiVersion
                        + " loaderStatus=" + loaderStatus);
                show("apiVersion=" + apiVersion + " loaderStatus=" + loaderStatus);
                closeConnection();
            }

            @Override
            public void onFailure(String reason) {
                Log.w(TAG, "bind failed reason=" + reason);
                show("failed: " + reason);
                closeConnection();
            }
        });
    }

    @Override
    protected void onDestroy() {
        closeConnection();
        super.onDestroy();
    }

    private void show(String text) {
        statusView.setText(text);
    }

    private void closeConnection() {
        if (connection != null) {
            connection.close();
            connection = null;
        }
    }
}
