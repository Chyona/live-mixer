package com.yihuijian.mobile

import android.app.Application
import android.graphics.Color
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewmodel.compose.viewModel
import com.yihuijian.mobile.core.data.AppController
import com.yihuijian.mobile.core.ui.YihuijianTheme
import com.yihuijian.mobile.feature.YihuijianApp

class AppViewModel(application: Application) : AndroidViewModel(application) {
    val controller = AppController(application.applicationContext)

    override fun onCleared() {
        controller.dispose()
    }
}

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge(
            statusBarStyle = SystemBarStyle.dark(Color.TRANSPARENT),
            navigationBarStyle = SystemBarStyle.dark(Color.TRANSPARENT),
        )
        super.onCreate(savedInstanceState)
        setContent {
            YihuijianTheme {
                val vm: AppViewModel = viewModel()
                YihuijianApp(vm.controller)
            }
        }
    }
}
